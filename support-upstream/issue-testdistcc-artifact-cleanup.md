# Test cleanup hides filesystem errors in `testdistcc.py`

**Fork issue:** none filed separately; found in the review of [wiki-mod/distcc-ng#706](https://github.com/wiki-mod/distcc-ng/pull/706).
**Fixed by:** `_remove_test_file()` in the fork's `test/testdistcc.py`.
**Upstream location:** `test/testdistcc.py`, [`DashMD_DashMF_DashMT_Case.runtest()`](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/test/testdistcc.py#L1679-L1686) and [`DashWpMD_Case.runtest()`](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/test/testdistcc.py#L1695-L1703).
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-26).

## The problem

Both tests remove an older dependency file so that the next compile has to
write a new one. They ignore every `OSError`, not only a missing file. If the
old file cannot be removed, the test can read it and report success. This
affects the tests, not the distcc programs.

## Upstream code (unchanged as of the commit above, upstream)

```python
        try:
          os.remove('dotd_filename')
        except OSError:
          pass
```

## Fixed code (changed code as of the commit from distcc-ng fork)

```python
def _remove_test_file(filename):
    try:
        os.remove(filename)
    except OSError as e:
        if e.errno != errno.ENOENT:
            raise
```

The fork uses this helper wherever its tests remove an optional old file.

## Empirical verification

The fork's plain and pump test suites pass with the helper in
`ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:3a7600dabe2b3e5d6c9c1b5d120fe6fa20cd02eb7aebd52613647234b377d135`. The behavior difference follows from the code above; it was not
reproduced against upstream.
