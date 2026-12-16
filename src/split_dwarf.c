/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 *
 * distcc -- A simple distributed compiler system
 *
 * Copyright (C) 2026 by the distcc-ng maintainers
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

/*
 * What: Handles staged split DWARF data and transport.
 * Why: Pump returns DDWO only for the 600x protocols.
 * From: #398 #527
 */

#include <config.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "distcc.h"
#include "trace.h"
#include "rpc.h"
#include "bulk.h"
#include "util.h"
#include "hosts.h"
#include "exitcode.h"
#include "split_dwarf.h"
#include "snprintf.h"

/*
 * What: Returns the DWO name beside a received object.
 * Why: Clients and servers must use the same DWO stem.
 * From: #398, #527
 */
char *dcc_make_dwo_fname(const char *object)
{
    const char *base = dcc_find_basename(object);
    const char *ext = dcc_find_extension_const(base);
    size_t len = strlen(object);
    char *out;

    if (ext != NULL && ext != base)
        len = (size_t)(ext - object);
    else if (len != 0 && object[len - 1] == '.')
        len--;
    out = malloc(len + sizeof(".dwo"));
    if (!out)
        return NULL;
    memcpy(out, object, len);
    memcpy(out + len, ".dwo", sizeof(".dwo"));
    return out;
}

/*
 * What: Stages split debug output in a private directory.
 * Why: The DWO name needs an offset-safe client path.
 * From: #398, #527
 */
int dcc_stage_split_dwarf_output(const char *output, int embedded,
                               char **object, char **dwo,
                               char **server_dir, char **client_dir)
{
    static const char pad[] =
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
    const char *base = dcc_find_basename(output);
    const char *slash = base != output ? base - 1 : NULL;
    char *stage = NULL, *dest = NULL, *leaf = NULL;
    char *staged_object = NULL, *staged_dwo = NULL;
    int ret = EXIT_OUT_OF_MEMORY;

    if (!base[0] || strchr(base, '/') ||
        strcmp(base, ".") == 0 || strcmp(base, "..") == 0)
        return EXIT_BAD_ARGUMENTS;

    if (slash != NULL && slash != output)
        dest = strndup(output, (size_t)(slash - output));
    else
        dest = strdup(slash == output ? "/" : ".");
    leaf = dcc_make_dwo_fname(base);
    if (!dest || !leaf)
        goto done;
    if (strcmp(leaf, base) == 0) {
        ret = EXIT_BAD_ARGUMENTS;
        goto done;
    }

    ret = dcc_get_new_tmpdir(&stage);
    if (ret)
        goto done;

    /* What: Grow the stage with server-generated names.
     * Why: ELF string relocation offsets must stay fixed.
     * From: #398, #527 */
    while (strlen(stage) < strlen(dest)) {
        size_t delta = strlen(dest) - strlen(stage);
        int width = delta >= sizeof(pad) ? (int)sizeof(pad) - 1 :
                    delta > 1 ? (int)delta - 1 : 1;
        char *next;
        if (checked_asprintf(&next, "%s/%.*s", stage, width, pad) < 0) {
            ret = EXIT_OUT_OF_MEMORY;
            goto done;
        }
        free(stage);
        stage = next;
        ret = dcc_mk_tmpdir(stage);
        if (ret)
            goto done;
    }

    if (checked_asprintf(&staged_dwo, "%s/%s", stage, leaf) < 0) {
        ret = EXIT_OUT_OF_MEMORY;
        goto done;
    }
    leaf[strlen(leaf) - 3] = 'o';
    leaf[strlen(leaf) - 2] = '\0';
    if (checked_asprintf(&staged_object, "%s/%s", stage,
                         embedded ? base : leaf) < 0) {
        ret = EXIT_OUT_OF_MEMORY;
        goto done;
    }
    if ((ret = dcc_add_cleanup(staged_object)) ||
        (ret = dcc_add_cleanup(staged_dwo)))
        goto done;

    *object = staged_object;
    *dwo = staged_dwo;
    *server_dir = stage;
    *client_dir = dest;
    free(leaf);
    return 0;

done:
    free(staged_object);
    free(staged_dwo);
    free(stage);
    free(dest);
    free(leaf);
    return ret;
}

/*
 * What: Checks for an enabled split-DWARF Pump protocol.
 * Why: Only those results insert DDWO before DOTD.
 * From: #398
 */
int dcc_protover_is_split_dwarf_pump(enum dcc_protover protover)
{
#ifdef HAVE_SPLIT_DWARF_PUMP
    return protover == DCC_VER_6000 || protover == DCC_VER_6001;
#else
    (void) protover;
    return 0;
#endif
}

/*
 * What: Maps a base Pump protocol to its DDWO variant.
 * Why: The compression and preprocessing stay the same.
 * From: #398
 */
enum dcc_protover dcc_split_dwarf_upgrade_protover(enum dcc_protover base)
{
#ifdef HAVE_SPLIT_DWARF_PUMP
    if (base == DCC_VER_3)
        return DCC_VER_6000;
    if (base == DCC_VER_5000)
        return DCC_VER_6001;
#endif
    return base;
}

/*
 * What: Receives nonempty DDWO beside the client object.
 * Why: The debugger resolves the DWO from that path.
 * From: #398 #527
 */
int dcc_retrieve_dwo(int net_fd, const char *output_fname,
                     struct dcc_hostdef *host)
{
#ifdef HAVE_SPLIT_DWARF_PUMP
    unsigned len, uncompr_len = 0;
    int ret;
    char *dwo_fname;

    /*
     * What: Read the DDWO length in its wire format.
     * Why: The fields follow the negotiated codec.
     * From: #398
     */
    if (host->compr == DCC_COMPRESS_ZSTD) {
        if ((ret = dcc_r_token_2int(net_fd, "DDWO", &len, &uncompr_len)))
            return ret;
    } else if ((ret = dcc_r_token_int(net_fd, "DDWO", &len))) {
        return ret;
    }

    /*
     * What: Skip the payload when DDWO is empty.
     * Why: The 600x dependency token must follow.
     * From: #398
     */
    if (len == 0)
        return 0;

    dwo_fname = dcc_make_dwo_fname(output_fname);
    if (!dwo_fname)
        return EXIT_OUT_OF_MEMORY;

    ret = dcc_r_file_timed(net_fd, dwo_fname, len, uncompr_len, host->compr);
    free(dwo_fname);
    return ret;
#else
    (void) net_fd;
    (void) output_fname;
    (void) host;
    return 0;
#endif
}
