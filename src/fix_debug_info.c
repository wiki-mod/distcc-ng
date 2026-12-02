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

/*
 * fix_debug_info.cc:
 * Performs search-and-replace in the debug info section of an ELF file.
 */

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

/*
 * Search in a memory buffer (starting at @p base and of size @p size)
 * for a string (@p search), and replace @p search with @p replace
 * in all null-terminated strings that contain @p search.
 *
 * What: Shared by both the raw <elf.h> path below and the HAVE_LIBELF
 * path -- decompression (where needed) always happens before this runs,
 * so this function itself never needs to know about ELF compression.
 * Why: The same-length constraint (assert(replace_len == search_len))
 * is what makes both paths safe: every byte offset and relocation into
 * this section stays valid, only the recompressed size (if any) can
 * change.
 * From: Issue #398
 */
#if defined(HAVE_ELF_H) || defined(HAVE_LIBELF)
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
#endif /* defined(HAVE_ELF_H) || defined(HAVE_LIBELF) */

#ifdef HAVE_LIBELF
/*
 * What: Finds a section by name via libelf's own section-header-string-
 * table lookup.
 * Why: gelf_* is class-independent (one code path for ELF32 and ELF64),
 * unlike FindElfSection() above, which explicitly duplicates its body
 * per class and warns future editors to keep the two copies consistent.
 * From: Issue #398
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

/* Rule-86 note: this libelf section rewrite is the shared ELF/DWARF
 * embedded-path rewrite capability AGENTS.md rule 86 ties to issue #305's
 * split DWARF; it is deliberately not extended to ".dwo" files (see #305/#527).
 */
/*
 * What: Replaces @p search with @p replace in one named section via
 * libelf, decompressing/recompressing around the edit if the section is
 * SHF_COMPRESSED or legacy GNU-compressed (".zdebug_*"). Returns the
 * replacement count (0 is not an error), or -1 if a section was left
 * mid-decompressed by a failed recompress.
 * Why: elf_compress()/elf_compress_gnu() invalidate any previously-fetched
 * Shdr/Elf_Data for this section (documented in libelf.h's own comment above
 * their declarations), so both are re-fetched after each compress/decompress
 * call rather than reused across it; a failed recompress must not be
 * papered over by writing the file anyway, since that would ship a
 * section stuck decompressed while its header still claims SHF_COMPRESSED.
 * From: Issue #398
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

  /* what: a ".zdebug_*" section is GNU-compressed but has no SHF_COMPRESSED.
   * why: it is (de)compressed by elf_compress_gnu(), keyed off the name here.
   * from: #398 */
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
    /* what: recompress GNU-style; ".zdebug_*" name is kept, so no rename.
     * why: a failed recompress returns -1 so the caller aborts the write.
     * from: #398 */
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
      /* Per libelf.h: a same-length edit can make the recompressed size
       * not shrink versus the header overhead; force it anyway so the
       * section keeps the SHF_COMPRESSED shape it had before this edit. */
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
 * What: libelf equivalent of update_debug_info() above.
 * Why: A single elf_update(ELF_C_WRITE) call lets libelf recompute the
 * whole section-header/offset layout itself, needed because a
 * recompressed section's size can differ from its original compressed
 * size even though the decompressed content is always the same length
 * as before the edit (see replace_string()'s same-length constraint).
 * Returns 0 on success or a non-fatal skip (an already-existing
 * elf_version(EV_CURRENT) call must precede any libelf use in this
 * process; done lazily here since this function may never be called).
 * Returns 1 if elf_update() itself failed, matching munmap_file()'s
 * existing precedent of failing the compile rather than trusting an
 * uncertain on-disk state after an attempted write-back.
 * From: Issue #398
 */
static int update_debug_info_libelf(const char *path, const char *search,
                                     const char *replace) {
  static const char *const debug_sections[] = {
    ".debug_info", ".debug_str", ".debug_line_str",
    /* what: GNU-compressed variants of the three above (".zdebug_*").
     * why: -Wa,--compress-debug-sections=zlib-gnu renames them with a "z".
     * from: #398 */
    ".zdebug_info", ".zdebug_str", ".zdebug_line_str"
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
      /* Nothing has been written to disk yet -- elf_update() below is
       * the only call that commits anything, so skipping it here leaves
       * the original file completely untouched, not half-edited. */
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
#endif /* HAVE_LIBELF */

/*
 * Edit the ELF file residing at @p path, changing all occurrences of
 * the path @p server_path to @p client_path in the debugging info.
 *
 * We're a bit sloppy about that; rather than properly parsing
 * the DWARF debug info, finding the DW_AT_comp_dir (compilation working
 * directory) field and the DW_AT_name (source file name) field,
 * we just do a search-and-replace in the ".debug_info" and ".debug_str"
 * sections.  But this is good enough.
 *
 * Returns 0 on success (whether or not the ".debug_info" and ".debug_str"
 * sections were found or updated).
 * Returns 1 on serious error that should cause distcc to fail.
 */
int dcc_fix_debug_info(const char *path, const char *client_path,
                              const char *server_path)
{
#if !defined(HAVE_ELF_H) && !defined(HAVE_LIBELF)
  rs_trace("no <elf.h> or libelf, so can't change %s to %s in debug info for %s",
           server_path, client_path, path);
  return 0;
#else
  /*
   * We can only safely replace a string with another of exactly
   * the same length.  (Replacing a string with a shorter string
   * results in errors from gdb.)
   * So we append trailing slashes on the client side path.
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
  /*
   * What: Prefers the libelf path over the raw <elf.h> one when both are
   * available.
   * Why: libelf correctly handles a compressed (SHF_COMPRESSED) debug
   * section via decompress/patch/recompress; the raw path silently finds
   * zero occurrences on one instead (issue #398), so it is only the
   * fallback for a toolchain without a libelf providing elf_compress.
   * From: Issue #398
   */
#ifdef HAVE_LIBELF
  return update_debug_info_libelf(path, server_path, client_path_plus_slashes);
#else
  return update_debug_info(path, server_path, client_path_plus_slashes);
#endif
#endif
}

#ifdef TEST
const char *rs_program_name;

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
