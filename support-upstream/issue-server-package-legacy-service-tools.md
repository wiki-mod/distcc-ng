# Server package scriptlets assume legacy service tools

**Fork issue:** None filed; tracked in [fork PR #702](https://github.com/wiki-mod/distcc-ng/pull/702).
**Fixed by:** [wiki-mod/distcc-ng#702](https://github.com/wiki-mod/distcc-ng/pull/702).
**Upstream location:** `packaging/RedHat/rpm.spec` server scriptlets; `packaging/RedHat/init.d/distcc`; `packaging/deb.sh` conversion.
**Checked against upstream commit:** [`8d569d192141615e26a3f0b65315822e7c814c3d`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-15).
**Searched upstream issues/PRs for:** `chkconfig`, `sysconfig/network`, and `adduser` with RPM or packaging. No matching fix for the affected scriptlets was found in the checked source.

## The problem

An RPM can install even when its scriptlets call a missing SysV manager or
assume obsolete files exist. The script can therefore report success while
the daemon was not started. The converted Debian server package also
requires the account tools its scriptlets invoke, even when the minimal base
system does not include them.

## Upstream code (unchanged as of the commit above, upstream)

The [server scriptlets](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/RedHat/rpm.spec#L122-L204)
select Red Hat service calls based on `/etc/redhat-release`, not on the
presence of those tools. The [init script](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/RedHat/init.d/distcc#L55-L75)
reads legacy init files. The [Debian conversion](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/deb.sh#L16-L18)
carries over RPM scripts via alien without adding their Debian dependency.

## Fixed code (changed code as of the commit from distcc-ng fork)

The Red Hat scriptlets use the packaged SysV integration only if its
prerequisites exist. They leave absent legacy configuration files alone.
The Debian conversion declares `adduser` on the server package; account
creation failures are not treated as successful installation.

## Empirical verification

The server RPM from [fork CI run](https://github.com/wiki-mod/distcc-ng/actions/runs/49589354929)
installed on Fedora 44 while logging missing `chkconfig`, init functions,
and legacy configuration. A separate Buildtools rebuild reproduced missing
`addgroup` and `adduser` on minimal Debian 13 without the dependency. The
fixed Buildtools packages installed and removed on both Fedora 44 and Debian
13, with an existing `distcc` account and a package-created log owned by
that account before removal. These are fork package tests, not executions of
an upstream-built package.

## Masked account creation on Red Hat systems

**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-26).

The [server `%post` script](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/packaging/RedHat/rpm.spec#L122-L136) creates the
service account with `useradd ... &>/dev/null || :`. If that fails, the package
is still installed, but the account is missing. The fork creates the account in
`%pre`, where RPM can still stop the installation, and only if it does not
exist yet. Upstream's own changelog states that `useradd` was moved to the
post-install stage in 3.0, without giving a reason.

Server packages built with `make rpm` and installed in a `fedora:44`
container (not the Buildtools image, which has no `dnf`), with `useradd`
replaced by a script that returns 77:

| Package | `dnf install` | Installed | Account |
|---|---|---|---|
| Fork before the fix | exit 0 | yes | missing |
| Fork after the fix | exit 1, shows the `useradd` error | no | missing |

A fresh installation and one with an existing account both succeeded with the
fixed package. An upstream-built package was not tested.
