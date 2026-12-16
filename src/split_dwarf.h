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
 * What: Declares split debug modes and transfer functions.
 * Why: DDWO pump protocols can be configured out.
 * From: #398 #527
 */

#ifndef _DISTCC_SPLIT_DWARF_H
#define _DISTCC_SPLIT_DWARF_H

/*
 * What: Uses shared protocol and host types from callers.
 * Why: distcc.h has no include guard.
 */

/*
 * What: Checks for an enabled split-DWARF Pump protocol.
 * Why: Only those results insert DDWO before DOTD.
 * From: #398
 */
int dcc_protover_is_split_dwarf_pump(enum dcc_protover protover);

/*
 * What: Maps a base Pump protocol to its DDWO variant.
 * Why: Non-Pump protocol values stay unchanged.
 * From: #398
 */
enum dcc_protover dcc_split_dwarf_upgrade_protover(enum dcc_protover base);

/*
 * What: Receives nonempty DDWO beside the client object.
 * Why: An empty DDWO must still be followed by DOTD.
 * From: #398 #527
 */
int dcc_retrieve_dwo(int net_fd, const char *output_fname,
                     struct dcc_hostdef *host);

/*
 * What: Returns the client DWO path for an object path.
 * Why: Both endpoints must derive the same DWO name.
 * From: #398, #527
 */
char *dcc_make_dwo_fname(const char *object);

/*
 * What: Lists the compiler's split-DWARF output modes.
 * Why: Embedded data has no separate transport payload.
 * From: #398, #527
 */
enum dcc_split_dwarf_mode {
    DCC_SPLIT_DWARF_NONE,
    DCC_SPLIT_DWARF_EXTERNAL,
    DCC_SPLIT_DWARF_EMBEDDED
};

/*
 * What: Records effective driver debug options.
 * Why: Job routing must not rescan option operands.
 * From: #398 #527
 */
struct dcc_debug_options {
    enum dcc_split_dwarf_mode split_mode;
    int has_debug_flags;
    int has_compilation_dir;
};

/*
 * What: Returns staged split output and client path names.
 * Why: DDWO needs a valid reference in the client object.
 * From: #398, #527
 */
int dcc_stage_split_dwarf_output(const char *output, int embedded,
                               char **object, char **dwo,
                               char **server_dir, char **client_dir);

#endif
