# `SystemIncludeDirectories_Case` and its C++ variant never run on multiarch systems (hard-coded `/usr/include/sys/types.h`)

**Fork issue:** none filed
**Fixed by:** branch [`dev/testsuite-run-isolation`](https://github.com/wiki-mod/distcc-ng/tree/dev/testsuite-run-isolation) (pull request not yet opened)
**Upstream location:** `test/testdistcc.py`, `SystemIncludeDirectories_Case.compileOpts()` (lines 1194-1202) and `CPlusPlus_SystemIncludeDirectories_Case.compileOpts()` (lines 1225-1233)
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-02)
**Searched upstream issues/PRs for:** `multiarch`, `SystemIncludeDirectories` — found
[distcc/distcc#127](https://github.com/distcc/distcc/issues/127) (closed, 2013): the reporter added the current `os.path.exists()` skip as a work-around and suggested "the better solution is to determine the actual path" via `gcc -print-multiarch`;
[distcc/distcc#131](https://github.com/distcc/distcc/issues/131) (open): the same hard-coded path fails on Haiku, whose headers are not under `/usr/include`.

## The problem

Both tests pass a system include directory with `-I` and include
`sys/types.h` (C) or `types.h` (C++) through it. They decide whether to run
with `os.path.exists("/usr/include/sys/types.h")` and raise `NotRunError`
otherwise. On Debian/Ubuntu multiarch the header is
`/usr/include/<triplet>/sys/types.h`, so both tests are skipped on those
systems. In this fork's CI (`ubuntu-latest`) they were `NotRun` in every
run, in plain and pump mode, for example C build run
[46926556856](https://github.com/wiki-mod/distcc-ng/actions/runs/46926556856),
job `make_check (ubuntu-latest)`:

```
SystemIncludeDirectories_Case  NOTRUN, This test requires /usr/include/sys/types.h
CPlusPlus_SystemIncludeDirectories_Case NOTRUN, This test requires /usr/include/sys/types.h
```

## Upstream code (unchanged as of the commit above, upstream)

`test/testdistcc.py:1194-1202` (the C++ variant at `:1225-1233` is the same
with `-I/usr/include/sys`):

```python
class SystemIncludeDirectories_Case(Compilation_Case):
    """Test -I/usr/include/sys"""

    def compileOpts(self):
        if os.path.exists("/usr/include/sys/types.h"):
          return "-I/usr/include/"
        else:
          raise comfychair.NotRunError (
              "This test requires /usr/include/sys/types.h")
```

## Fixed code (changed code as of the commit from distcc-ng fork)

`test/testdistcc.py`: one helper for both cases asks the test compiler
which file it opens for `<sys/types.h>` (`-H` prints `. <path>` for each
directly included header):

```python
def _sys_types_include_dir(case):
    out, err = case.runcmd(
        "printf '#include <sys/types.h>\\n' | %s -H -E -x c - -o /dev/null"
        % case._cc)
    for line in err.splitlines():
        m = re.match(r'^\. (/.+)/sys/types\.h$', line)
        if m:
            return m.group(1)
    raise comfychair.NotRunError(
        "the compiler did not report the path of <sys/types.h>")
```

`SystemIncludeDirectories_Case` uses `"-I%s/" % _sys_types_include_dir(self)`,
the C++ variant `"-I%s/sys" % _sys_types_include_dir(self)`.

## Empirical verification

`make distcc-maintainer-check pump-maintainer-check TESTDISTCC_OPTS="SystemIncludeDirectories_Case CPlusPlus_SystemIncludeDirectories_Case"`,
2026-12-02, local Docker:

| System | `-H` reports | Before (plain + pump) | After (plain + pump) |
|---|---|---|---|
| `ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:2fe8e8005e36207026f37067be1ec9535fa7d042e3fe145ac8f9f3ac4dd5913c` (Debian 13.6, gcc 14.2.0, multiarch) | `/usr/include/x86_64-linux-gnu/sys/types.h` | 4 × NOTRUN | 4 × OK |
| `alpine:3.22` (3.22.8, musl, no multiarch) | `/usr/include/sys/types.h` | not run | 4 × OK |

Not verified: Haiku (distcc/distcc#131); its second problem there, `types.h`
including `<time.h>` from the wrong directory, is not addressed by this
change.
