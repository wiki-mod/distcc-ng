# RPM packaging drops the selected Pump Python

**Fork issue:** No separate upstream ticket; one combined fork review.

**Fixed by:** [wiki-mod/distcc-ng#702](https://github.com/wiki-mod/distcc-ng/pull/702).

**Upstream location:** `Makefile.in` RPM target and `packaging/RedHat/rpm.spec` build phase; Debian conversion in `packaging/deb.sh`.

**Checked against upstream commit:** [`8d569d192141615e26a3f0b65315822e7c814c3d`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, 2026-12-15).

**Searched upstream issues/PRs for:** `/usr/bin/python pump`, `RPM Python pump`, and `alien python`. [#47](https://github.com/distcc/distcc/issues/47) is a historical Debian Pump/Python mismatch; no current upstream fix for the two configuration passes was found.

## The problem

A packager can explicitly select a Python interpreter in the initial configuration. The nested RPM build can detect a different Python and put its path and native extension into the shipped package. The Debian conversion takes the RPM contents. A native extension built for one CPython minor version cannot in general be used with another.

## Upstream code (unchanged as of the commit above, upstream)

The [RPM rule](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/Makefile.in#L981-L986) invokes `rpm.sh` without carrying the chosen Makefile Python. The [spec](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/RedHat/rpm.spec#L36-L49) invokes `./configure` again, with no explicit Python argument. The [Debian conversion](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/deb.sh#L16-L18) converts the resulting RPM with alien.

## Fixed code (changed code as of the commit from distcc-ng fork)

The fork carries the initial configure decision into the inner packaging build. The packaged client declares the matching interpreter on each package format. The server and debug-only packages do not gain that dependency.

## Empirical verification

[Fork CI package run #102](https://github.com/wiki-mod/distcc-ng/actions/runs/49498677714) builds with a second Python detection. Its shipped RPM and Debian clients use `/usr/bin/python` and contain a CPython 3.14 extension. Neither package declares Python. In the distcc-ng Buildtools environment with Python 3.13 but without `/usr/bin/python`, the unmodified Debian Pump wrapper fails before distributing a job. Using the built 3.14 extension with Python 3.13 also fails. A fork RPM built with the original configure Python carried through to the inner build contains and loads the matching 3.13 extension. This is fork packaging evidence for the shared handoff mechanism, not a separate upstream package test.
