# `make -j check` and concurrent test runs share `_testtmp/<test>` and port 42000

**Fork issue:** none filed
**Fixed by:** branch [`dev/testsuite-run-isolation`](https://github.com/wiki-mod/distcc-ng/tree/dev/testsuite-run-isolation) (pull request not yet opened)
**Upstream location:** `test/comfychair.py`, `TestCase._enter_rundir()`; `test/testdistcc.py`, `DISTCC_TEST_PORT`, `WithDaemon_Case.startDaemon()`, `NoDetachDaemon_Case.startDaemon()`, `Compile_c_Case.runtest()`; `Makefile.in`, `maintainer-check`
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-02)
**Searched upstream issues/PRs for:** `_testtmp`, `make -j check`, `parallel make check`, `DISTCC_TEST_PORT`, `testdistcc port`, `Compile_c_Case`, `NoDetachDaemon` -- no report of the shared directory or the shared port. Related: [distcc/distcc#522](https://github.com/distcc/distcc/issues/522) (open, `NoDetachDaemon_Case` fails on Linux, cause not stated there) and [distcc/distcc#594](https://github.com/distcc/distcc/pull/594) (closed, not merged, no-detach test harness waits).

## The problem

`make check` runs `maintainer-check`, whose prerequisites
`distcc-maintainer-check`, `include-server-maintainer-check` and
`pump-maintainer-check` each run `test/testdistcc.py`. Under `make -j`, the
plain run and the pump run execute at the same time in the same build
directory. Two runs started from different checkouts on one host run at the
same time as well. The test suite gives a run no state of its own:

1. **Shared test directory.** `TestCase._enter_rundir()` places every test
   in `<cwd>/_testtmp/<class name>` and removes that directory with
   `shutil.rmtree()` first. Both runs execute the same class names, so each
   deletes and overwrites the other's files, including the daemon pidfile
   a test later uses to stop its own daemon.
2. **Shared port.** Every test daemon starts on the fixed
   `DISTCC_TEST_PORT = 42000`. `WithDaemon_Case.startDaemon()` moves to the
   next port on `EXIT_BIND_FAILED`, but `NoDetachDaemon_Case.startDaemon()`
   does not: it starts the daemon in the background and waits until any
   process accepts a connection on that port. Upstream's own comment there
   says "FIXME: This does not work well if it happens to get the same port
   as an existing server, because we can't catch the error."
3. **Clock race in `Compile_c_Case`, independent of concurrency.** The test
   waits until `time.time()` reaches `time_ref` and then writes the `.d`
   file. `dcc_fresh_dependency_exists()` compares the file's `st_mtime`,
   which the kernel takes from a coarser clock that can lag `time.time()`
   by a few milliseconds, so a `.d` file written just after the second
   boundary can still carry the previous second and is reported as
   `old dotd file`.

## Upstream code (unchanged as of the commit above, upstream)

`test/comfychair.py:57-66`:

```python
    def _enter_rundir(self):
        self.basedir = os.getcwd()
        self.add_cleanup(self._restore_directory)
        self.rundir = os.path.join(self.basedir,
                                   '_testtmp',
                                   self.__class__.__name__)
        self.tmpdir = os.path.join(self.rundir, 'tmp')
        shutil.rmtree(self.rundir, ignore_errors=1)
        os.makedirs(self.tmpdir)
        os.chdir(self.rundir)
```

`test/testdistcc.py:171`:

```python
DISTCC_TEST_PORT             = 42000
```

`test/testdistcc.py:1561-1577` (`NoDetachDaemon_Case.startDaemon()`):

```python
    def startDaemon(self):
        # FIXME: This  does not work well if it happens to get the same
        # port as an existing server, because we can't catch the error.
        cmd = (self.distccd() +
               "--no-detach --daemon --verbose --log-file %s --pid-file %s "
               "--port %d --allow 127.0.0.1 --enable-tcp-insecure --sysroot %s" %
               ...)
        self.pid = self.runcmd_background(cmd)
        self.add_cleanup(self.killDaemon)
        # Wait until the server is ready for connections.
        time.sleep(0.2)   # Give distccd chance to start listening on the port
        sock = socket.socket()
        while sock.connect_ex(('127.0.0.1', self.server_port)) != 0:
            time.sleep(0.2)
```

`test/testdistcc.py:765`:

```python
          time_ref = time.time() + 1
```

## Fixed code (changed code as of the commit from distcc-ng fork)

- `test/comfychair.py`: `run_root()` creates one directory per test run
  with `tempfile.mkdtemp(prefix='run-', dir='_testtmp')`; every test
  directory lives below it (`rundir_parent()`). The run root is removed
  after a passing run and kept, with its path printed, after a failing one.
- `test/testdistcc.py`: `_start_daemon_on_free_port(case, first_port,
  start_once)` is the only place that chooses a test daemon's port. It moves
  to the next port on `EXIT_BIND_FAILED` up to 65535 and accepts a port only
  on the daemon's own success: the exit status of a detaching daemon, which
  binds before it detaches, or the pidfile of a `--no-detach` daemon, which
  is written after the bind (`src/dparent.c`). No connection probe is used,
  so a test cannot mistake another run's daemon for its own.
- `Compile_c_Case` takes `time_ref` from the `.d` file's own `st_mtime`,
  rewriting the file until that second is later than every dependency's
  `st_ctime` second, so both sides of the comparison use the kernel's file
  clock.
- `Makefile.in`: `daemon-installcheck` uses its own `mktemp -d` directory
  under `_testtmp` instead of the fixed `_testtmp/daemon-installcheck`.

## Empirical verification

All runs inside `ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:2fe8e8005e36207026f37067be1ec9535fa7d042e3fe145ac8f9f3ac4dd5913c`.

Before the fix, on this fork's tree at the same test-harness state as
upstream for points 1 and 2:

- `make -j40 check` failed in every run (5 of 5 on a 20-CPU host, also on a
  12-CPU host with `-j24`). `Compile_c_Case` failed in all 5 runs with
  `No such file or directory` for its own files.
- With the plain and pump runs in separate copies of the tree but the same
  port, 3 of 3 runs still failed: twice a daemon could not start because,
  as a port dump taken at the failure showed, a freshly started daemon of
  the other run held port 42000.
- With separate copies and separate ports, 3 of 3 runs passed.
- A `.d`-file probe that writes a file right after each second boundary got
  an `st_mtime` in the previous second in 3 of 300 writes (lag up to
  2.59 ms); one isolated run failed `Compile_c_Case` with
  `old dotd file "dotd"`.

After the fix:

- `make -j40 check`: 3 of 3 runs passed, no run root or daemon left behind;
  on the 12-CPU host 2 of 2 runs of `make -j24 check` passed.
- Two complete `make -j40 check` runs at the same time from two directories:
  2 of 2 pairs passed.
- With ports 42000-42005 held by another process, the daemon tests moved on
  and bound port 42006.
- `Compile_c_Case` passed 40 of 40 single runs; with `time_ref` deliberately
  set one second after the `.d` file's mtime it failed with
  `old dotd file`, and the failing run kept its run root.
