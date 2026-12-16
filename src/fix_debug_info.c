/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 * Copyright 2007 Google Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301,
 * USA.
*/

/* Author: Fergus Henderson */


#include <config.h>

#include <assert.h>
#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#ifdef HAVE_ELF_H
  #include <elf.h>
#endif
#ifdef HAVE_LIBELF
  #include <gelf.h>
  #include <libelf.h>
#endif

#include <sys/stat.h>
#ifdef HAVE_SYS_MMAN_H
  #include <sys/mman.h>
#endif

#include "trace.h"
#include "fix_debug_info.h"

#ifdef HAVE_LIBELF
/*
 * What: Replaces an exact byte sequence in a buffer.
 * Why: Equal string lengths preserve relocation offsets.
 * From: #398, #527
 */
static int replace_string(void *base, size_t size,
                           const char *search, const char *replace) {
  char *start = (char *) base;
  char *end = (char *) base + size;
  int count = 0;
  char *p;
  size_t search_len = strlen(search);
  size_t replace_len = strlen(replace);

  assert(replace_len == search_len);

  if (size < search_len + 1)
    return 0;
  for (p = start; p < end - search_len - 1; p++) {
    if (memcmp(p, search, search_len) == 0) {
      memcpy(p, replace, replace_len);
      count++;
    }
  }
  return count;
}

/*
 * What: Finds a section through its ELF string-table name.
 * Why: GElf handles both ELF32 and ELF64 layouts.
 * From: #398, #526
 */
static Elf_Scn *find_section_libelf(Elf *elf, const char *name) {
  size_t shstrndx;
  Elf_Scn *scn = NULL;

  if (elf_getshdrstrndx(elf, &shstrndx) != 0) {
    return NULL;
  }
  while ((scn = elf_nextscn(elf, scn)) != NULL) {
    GElf_Shdr shdr;
    const char *section_name;
    if (gelf_getshdr(scn, &shdr) != &shdr) {
      continue;
    }
    section_name = elf_strptr(elf, shstrndx, shdr.sh_name);
    if (section_name != NULL && strcmp(section_name, name) == 0) {
      return scn;
    }
  }
  return NULL;
}


/*
 * What: Rewrites one debug section with libelf.
 * Why: Compression invalidates its header and data views.
 * From: #398, #526, #527
 */
static int update_section_libelf(Elf *elf, const char *path,
                                  const char *section_name,
                                  const char *search, const char *replace) {
  Elf_Scn *scn = find_section_libelf(elf, section_name);
  GElf_Shdr shdr;
  Elf_Data *data;
  int gnu_compressed;
  int shf_compressed;
  int count;

  if (scn == NULL) {
    rs_trace("file %s has no \"%s\" section", path, section_name);
    return 0;
  }
  if (gelf_getshdr(scn, &shdr) != &shdr) {
    rs_log_warning("gelf_getshdr on \"%s\" section of file %s failed: %s",
                   section_name, path, elf_errmsg(-1));
    return 0;
  }

  /*
   * What: Selects GNU or standard ELF section compression.
   * Why: The GNU z-prefix is used without SHF_COMPRESSED.
   * From: #398, #526
   */
  gnu_compressed = strncmp(section_name, ".zdebug", 7) == 0;
  shf_compressed = !gnu_compressed && (shdr.sh_flags & SHF_COMPRESSED) != 0;

  if (gnu_compressed && elf_compress_gnu(scn, 0, 0) < 0) {
    rs_log_warning("elf_compress_gnu (decompress) on \"%s\" section of file %s"
                   " failed: %s -- leaving this section unrewritten",
                   section_name, path, elf_errmsg(-1));
    return 0;
  }
  if (shf_compressed && elf_compress(scn, 0, 0) < 0) {
    rs_log_warning("elf_compress (decompress) on \"%s\" section of file %s"
                   " failed: %s -- leaving this section unrewritten",
                   section_name, path, elf_errmsg(-1));
    return 0;
  }

  data = elf_getdata(scn, NULL);
  if (data == NULL) {
    rs_log_warning("elf_getdata on \"%s\" section of file %s failed: %s",
                   section_name, path, elf_errmsg(-1));
    return 0;
  }

  count = replace_string(data->d_buf, data->d_size, search, replace);
  if (count == 0) {
    rs_trace("\"%s\" section of file %s has no occurrences of \"%s\"",
             section_name, path, search);
  } else {
    rs_log_info("updated \"%s\" section of file \"%s\": "
                "replaced %d occurrences of \"%s\" with \"%s\"",
                section_name, path, count, search, replace);
    elf_flagdata(data, ELF_C_SET, ELF_F_DIRTY);
  }

  if (gnu_compressed) {
    /*
     * What: Restores GNU compression under the same name.
     * Why: Recompression failure must prevent any write.
     * From: #398, #526
     */
    int rc = elf_compress_gnu(scn, 1, 0);
    if (rc == 0) {
      rc = elf_compress_gnu(scn, 1, ELF_CHF_FORCE);
    }
    if (rc < 0) {
      rs_log_warning("elf_compress_gnu (recompress) on \"%s\" section of"
                     " file %s failed: %s", section_name, path, elf_errmsg(-1));
      return -1;
    }
  } else if (shf_compressed) {
    int rc = elf_compress(scn, ELFCOMPRESS_ZLIB, 0);
    if (rc == 0) {
      /*
       * What: Forces the original ELF compression format.
       * Why: Fixed-size edits need not compress to fewer bytes.
       * From: #398, #526
       */
      rc = elf_compress(scn, ELFCOMPRESS_ZLIB, ELF_CHF_FORCE);
    }
    if (rc < 0) {
      rs_log_warning("elf_compress (recompress) on \"%s\" section of file %s"
                     " failed: %s", section_name, path, elf_errmsg(-1));
      return -1;
    }
  }

  return count;
}

/*
 * What: Rewrites and commits the ELF debug sections.
 * Why: One libelf write computes new section offsets.
 * From: #398, #526, #671
 */
static int update_debug_info_libelf(const char *path, const char *search,
                                     const char *replace) {
  static const char *const debug_sections[] = {
    ".debug_info", ".debug_str", ".debug_line_str",
    /*
     * What: Includes GNU-compressed DWARF section names.
     * Why: Legacy compression signals itself by the z-prefix.
     * From: #398, #526
     */
    ".zdebug_info", ".zdebug_str", ".zdebug_line_str",
    /*
     * What: Includes split-unit string and debug sections.
     * Why: A DWO can repeat the server path from its object.
     * From: #398, #527
     */
    ".debug_info.dwo", ".debug_str.dwo", ".debug_line_str.dwo",
    ".zdebug_info.dwo", ".zdebug_str.dwo", ".zdebug_line_str.dwo"
  };
  size_t i;
  int fd;
  Elf *elf;
  int need_write = 0;

  if (elf_version(EV_CURRENT) == EV_NONE) {
    rs_log_warning("elf_version failed: %s -- skipping debug-info rewrite",
                   elf_errmsg(-1));
    return 0;
  }

  fd = open(path, O_RDWR);
  if (fd < 0) {
    rs_log_error("error opening file '%s': %s", path, strerror(errno));
    return 0;
  }

  elf = elf_begin(fd, ELF_C_RDWR, NULL);
  if (elf == NULL) {
    rs_log_warning("elf_begin on '%s' failed: %s -- skipping debug-info"
                   " rewrite", path, elf_errmsg(-1));
    close(fd);
    return 0;
  }

  if (elf_kind(elf) != ELF_K_ELF) {
    rs_trace("file %s is not a plain ELF file, skipping debug-info rewrite",
             path);
    elf_end(elf);
    close(fd);
    return 0;
  }

  for (i = 0; i < sizeof(debug_sections) / sizeof(debug_sections[0]); i++) {
    int count = update_section_libelf(elf, path, debug_sections[i],
                                       search, replace);
    if (count < 0) {
      /*
       * What: Discards buffered section edits on failure.
       * Why: Skipping elf_update leaves the disk file intact.
       * From: #398, #526
       */
      rs_log_warning("aborting debug-info rewrite of '%s' without writing,"
                     " to avoid leaving it half-edited", path);
      elf_end(elf);
      close(fd);
      return 0;
    }
    if (count > 0) {
      need_write = 1;
    }
  }

  if (need_write && elf_update(elf, ELF_C_WRITE) < 0) {
    rs_log_warning("elf_update on '%s' failed: %s", path, elf_errmsg(-1));
    elf_end(elf);
    close(fd);
    return 1;
  }

  elf_end(elf);
  close(fd);
  return 0;
}
#endif

/*
 * What: Maps an ELF server path to the client path.
 * Why: Padded replacements preserve debug string offsets.
 * From: #398, #527, #671
 */
int dcc_fix_debug_info(const char *path, const char *client_path,
                              const char *server_path)
{
#ifndef HAVE_LIBELF
  /*
   * What: Leaves non-ELF platforms without a rewrite.
   * Why: ELF builds require libelf during configuration.
   * From: #671
   */
  rs_trace("no libelf, so can't change %s to %s in debug info for %s",
           server_path, client_path, path);
  return 0;
#else
  /*
   * What: Allocates room for an offset-preserving path.
   * Why: Changing string widths invalidates debug offsets.
   * From: #398, #527
   */
  size_t client_path_len = strlen(client_path);
  size_t server_path_len = strlen(server_path);
  assert(client_path_len <= server_path_len);
  char *client_path_plus_slashes = malloc(server_path_len + 1);
  if (!client_path_plus_slashes) {
    rs_log_crit("failed to allocate memory");
    return 1;
  }
  strcpy(client_path_plus_slashes, client_path);
  while (client_path_len < server_path_len) {
    client_path_plus_slashes[client_path_len++] = '/';
  }
  client_path_plus_slashes[client_path_len] = '\0';
  rs_log_info("client_path_plus_slashes = %s", client_path_plus_slashes);
  int ret = update_debug_info_libelf(path, server_path,
                                     client_path_plus_slashes);
  free(client_path_plus_slashes);
  return ret;
#endif
}

#ifdef TEST
const char *rs_program_name;

/*
 * What: Runs the standalone ELF rewrite harness.
 * Why: Fixtures need the same rewrite as the daemon.
 * From: #398, #526
 */
int main(int argc, char **argv) {
  rs_program_name = argv[0];
  rs_add_logger(rs_logger_file, RS_LOG_DEBUG, NULL, STDERR_FILENO);
  rs_trace_set_level(RS_LOG_DEBUG);
  if (argc != 4) {
    rs_log_error("Usage: %s <filename> <client-path> <server-path>",
                 rs_program_name);
    exit(1);
  }
  return dcc_fix_debug_info(argv[1], argv[2], argv[3]);
}
#endif
