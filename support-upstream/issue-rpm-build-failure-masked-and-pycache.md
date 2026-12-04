# `make rpm` returns 0 when `rpmbuild` fails, and rpm builds on Fedora/RHEL stop on unpackaged `*.opt-1.pyc`

**Fork issue:** none filed
**Fixed by:** branch [`dev/rpm-spec-comment-macros`](https://github.com/wiki-mod/distcc-ng/tree/dev/rpm-spec-comment-macros) (pull request not yet opened)
**Upstream location:** `packaging/rpm.sh` line 62 (`trap`); `packaging/RedHat/rpm.spec` lines 53 and 73 (`python_install_record`); comments at lines 6 and 109
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-02)
**Searched upstream issues/PRs for:** `rpm.sh`, `make rpm`, `unpackaged`, `opt-1.pyc`, `Macro expanded in comment`, `rpmbuild` — found:
[distcc/distcc#41](https://github.com/distcc/distcc/issues/41) (open, Fedora 10): item 2 with Python 2 `*.pyo` files, same cause, never fixed;
[distcc/distcc#282](https://github.com/distcc/distcc/issues/282) (open) and [distcc/distcc#418](https://github.com/distcc/distcc/issues/418) (closed): after `rpmbuild` failed, `make deb` still ran `deb.sh` and stopped with `File "*.rpm" not found` — the visible effect of item 1, not reported as such;
the #418 maintainer reply states that `make deb` / `make rpm` are not supported upstream.

## The problem

**1. `make rpm` reports success when `rpmbuild` fails.** `packaging/rpm.sh`
runs under `sh -e` and installs this trap:

```sh
trap 'rm -rf $RPM_SOURCE_DIR $RPM_BUILD_DIR; exit $?' EXIT HUP INT TERM
```

When `rpmbuild` fails, `sh -e` ends the script and runs the EXIT trap. In
the trap, `$?` is evaluated after `rm -rf`, which succeeds, so the script
always exits 0. `make rpm` then reports success without any `.rpm` file.
The same trap also turns HUP/INT/TERM into exit 0.

**2. rpm builds on Fedora/RHEL stop on unpackaged `*.opt-1.pyc`.**
`rpm.spec` takes the Python file list from `setup.py install --record`
(`python_install_record`, lines 53 and 73). After `%install`, the
Fedora/RHEL build root policy runs `brp-python-bytecompile`, which adds a
`*.opt-1.pyc` for every module in `__pycache__`. Those files are not in the
record, so `rpmbuild` stops with `Installed (but unpackaged) file(s) found`.
Because of item 1, `make rpm` still returns 0.

**3. Macros in spec comments (lower severity).** rpm expands macros in
comments. Upstream lines 6 and 109 produce `warning: Macro expanded in
comment`. In upstream this is only a warning. In this fork a comment also
contained `%setup`; rpm 6.0.x expands that into multi-line shell code
that leaves the comment, which broke `%prep` (fork-only, see below).

## Upstream code (unchanged as of the commit above, upstream)

`packaging/rpm.sh:62`:

```sh
trap 'rm -rf $RPM_SOURCE_DIR $RPM_BUILD_DIR; exit $?' EXIT HUP INT TERM
```

`packaging/RedHat/rpm.spec:53` and `:73`:

```
make DESTDIR=${RPM_BUILD_ROOT} PYTHON_INSTALL_RECORD=python_install_record install
...
%files -f python_install_record
```

`packaging/RedHat/rpm.spec:6` and `:109`:

```
#%define _docdir %{_datadir}/doc/%{name}-%{version}
#%dir %{_sysconfdir}/init.d
```

## Fixed code (changed code as of the commit from distcc-ng fork)

`packaging/rpm.sh`:

```sh
# Save $? before rm runs: rm resets it to 0 and would hide a failed rpmbuild.
cleanup() {
  rc=$?
  rm -rf "$RPM_SOURCE_DIR" "$RPM_BUILD_DIR"
  exit $rc
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
```

A function instead of an inline trap string, because ShellCheck reports
`rc` as unassigned (SC2154) inside the trap string.

`packaging/RedHat/rpm.spec`, `%install`:

```
make DESTDIR=${RPM_BUILD_ROOT} PYTHON_INSTALL_RECORD=python_install_record install
# brp-python-bytecompile (Fedora/RHEL) adds *.opt-1.pyc after %%install, so
# setup.py's --record list cannot name them. List each __pycache__ directory
# instead of its single files; %%files then takes whatever it holds.
sed -i -e 's,/__pycache__/[^/]*\.pyc$,/__pycache__,' python_install_record
sort -u -o python_install_record python_install_record
```

Comments: every literal `%` is written as `%%`, e.g.
`#%%dir %%{_sysconfdir}/init.d`.

Fork-only parts of the same branch, not applicable to upstream: the
`%setup` comment (fork line 54) and `--sbindir=%{_sbindir}` for the
fork's `%{_sbindir}/update-distcc-symlinks` entry in `%files` (Fedora 42+
sets `%{_sbindir}` to `/usr/bin`). Upstream's `%files` has no
`update-distcc-symlinks` entry at all, which is the failure reported in
distcc/distcc#282 and #418; adding that entry upstream also needs
`--sbindir=%{_sbindir}` to work on Fedora 42+.

## Empirical verification

Container `fedora:44` (rpm 6.0.2, gcc 16.2.1, glibc 2.43), local Docker,
2026-12-02. Each run: `./autogen.sh && ./configure && make && make rpm`.

| Tree | `make rpm` exit | Result in log | `.rpm` files |
|---|---|---|---|
| upstream `8d569d19` | 0 | `src/filename.c` `-Werror=discarded-qualifiers` (entry 60), `Bad exit status ... (%build)` | 0 |
| upstream `8d569d19` + entry-60 fix | 0 | `Installed (but unpackaged) file(s) found`: 23 × `include_server/__pycache__/*.cpython-314.opt-1.pyc` (added by `brp-python-bytecompile`) and `/usr/sbin/update-distcc-symlinks` (distcc/distcc#282, #418) | 0 |
| fork, fixed `rpm.sh` + original spec | 2 | `Bad exit status ... (%prep)` | 0 |
| fork, fixed `rpm.sh` + fixed spec | 0 | 5 × `Wrote:` | 5 |

For the last row: `dnf install` of the built packages exits 0, `rpm -V`
reports no deviations, the client package contains 23 `.pyc` and 23
`.opt-1.pyc`, `pump --startup` / `--shutdown` exit 0, and a compile through
`distcc` in pump mode exits 0.

Trap alone, `bash` and `dash`, the `cleanup()` lines above: a failing
command exits 1, SIGTERM exits 1, success exits 0; the temporary directory
is removed in all three cases. The original trap exits 0 for the failing
command under both shells.
