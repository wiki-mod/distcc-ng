#!/usr/bin/env python3
"""Check split debug data after remote compilation and local linking."""

import os
from pathlib import Path
import re
import shlex
import shutil

import comfychair
import testdistcc


SOURCE = """struct Proof { int one; int two; };
int main(void) {
    struct Proof point = { 12, 30 };
    return point.one + point.two != 42;
}
"""


# What: Shares debugger and daemon checks for split DWARF.
# Why: A returned file does not prove a usable reference.
# From: #398, #527
class SplitDwarfCase(testdistcc.WithDaemon_Case):
    # What: Executes a command in the selected fixture tree.
    # Why: Native artifacts must not satisfy remote tests.
    # From: #398, #527
    def in_directory(self, directory, command):
        cwd = os.getcwd()
        try:
            os.chdir(directory)
            return self.runcmd(command)
        finally:
            os.chdir(cwd)

    # What: Checks the debugger can resolve a real type.
    # Why: GDB can exit zero after missing a split unit.
    # From: #398, #527
    def check_debugger(self, binary, debug_dir, expect_source):
        commands = debug_dir / "gdb_commands"
        commands.write_text("ptype struct Proof\nlist main\n", encoding="utf-8")
        output, errors = self.in_directory(
            debug_dir,
            "DEBUGINFOD_URLS='' gdb -nx -q -batch --command=gdb_commands "
            + shlex.quote(str(binary)),
        )
        self.assert_re_search(r"int one;", output)
        self.assert_re_search(r"int two;", output)
        self.assert_(not re.search(r"DWO CU|DWARF Error", errors), errors)
        if expect_source:
            self.assert_re_search(r"return point.one \+ point.two", output)
            self.assert_(not errors, errors)

    # What: Compiles, links and debugs an isolated fixture.
    # Why: Separate paths expose incorrect debug links.
    # From: #398, #527
    def compile_fixture(self, case, compiler, options, remote, expect_source):
        case.mkdir()
        filename = case.name + ".c"
        (case / filename).write_text(SOURCE, encoding="utf-8")
        (case / "build").mkdir()
        (case / "link").mkdir()
        (case / "debug").mkdir()
        args = (
            shlex.quote(compiler) + " -g -O0 " + options
            + " -MD -MF build/result.d -c " + shlex.quote(filename)
            + " -o build/result.obj"
        )
        if remote:
            args = self.distcc_without_fallback() + args
        self.in_directory(case, args)
        object_file = case / "build/result.obj"
        dep_file = case / "build/result.d"
        self.assert_(object_file.stat().st_size > 0)
        self.assert_re_search(re.escape(filename), dep_file.read_text(encoding="utf-8"))
        binary = case / "link/program"
        command = " ".join(map(shlex.quote, [compiler, str(object_file), "-o",
                                               str(binary)]))
        self.in_directory(case, command)
        self.in_directory(case / "link", "./program")
        self.check_debugger(binary, case / "debug", expect_source)
        return filename

    # What: Validates this compile's own remote job log.
    # Why: An earlier job can use the same protocol.
    # From: #398, #527
    def check_remote_job(self, offset, filename, protocol):
        summary = r"COMPILE_OK[^\n]*%s" % re.escape(filename)
        self.waitForLogPattern(summary, 5)
        log = Path(self.daemon_logfile).read_bytes()[offset:].decode("utf-8")
        found = re.findall(r"accepted job with protover (\d+)\b", log)
        self.assert_equal(found, [str(protocol)])
        self.assert_equal(len(re.findall(summary, log)), 1)

    # What: Validates deliberate compilation on the client.
    # Why: A remote success can still silently lose debug.
    # From: #398, #527
    def check_local_job(self, case, compiler, options, reason, want_dwo=None):
        daemon_log = Path(self.daemon_logfile)
        daemon_offset = daemon_log.stat().st_size
        client_log = Path(os.environ["DISTCC_LOG"])
        client_offset = client_log.stat().st_size if client_log.exists() else 0
        self.compile_fixture(case, compiler, options, True, True)
        if want_dwo is not None:
            self.check_dwo(case, want_dwo)
        log = daemon_log.read_bytes()[daemon_offset:].decode("utf-8")
        self.assert_("COMPILE_OK" not in log, log)
        self.assert_("accepted job" not in log, log)
        client_delta = client_log.read_bytes()[client_offset:].decode("utf-8")
        self.assert_re_search(reason, client_delta)


    # What: Validates the expected split debug side file.
    # Why: A usable debugger can still hide a format change.
    # From: #398, #527
    def check_dwo(self, case, want_dwo):
        dwo = case / "build/result.dwo"
        if want_dwo:
            self.assert_(dwo.exists(), f"expected DWO file: {dwo}")
            self.assert_(dwo.stat().st_size > 0)
        else:
            self.assert_(not dwo.exists(), f"unexpected DWO file: {dwo}")


# What: Tests compiler and compression combinations.
# Why: DDWO and embedded data use different wire paths.
# From: #398, #527
class SplitDwarfDebugger_Case(SplitDwarfCase):
    # What: Checks the received split artifact through GDB.
    # Why: A server filename leaves correct bytes unusable.
    # From: #398, #527
    def runtest(self):
        if not shutil.which("gdb"):
            raise comfychair.NotRunError("GDB is not available")
        version, errors = self.runcmd(self.distcc() + "--version")
        self.assert_(not errors, errors)
        if "split-DWARF pump-mode support" not in version:
            raise comfychair.NotRunError("split-DWARF Pump is disabled")
        modes = [
            ("split-lzo", "lzo,cpp", 6000, "-gsplit-dwarf", True),
            ("target-pair", "lzo,cpp", 3, "-MT -gsplit-dwarf", False),
            ("target-joined", "lzo,cpp", 3, "-MT-gsplit-dwarf", False),
            ("quoted-target", "lzo,cpp", 3, "-MQ -gsplit-dwarf", False),
            ("split-dump-target", "lzo,cpp", 6000,
             "-gsplit-dwarf -MT -dumpdir", True),
        ]
        if "Zstd compression support" in version:
            modes += [
                ("split-zstd", "zstd,cpp", 6001, "-gsplit-dwarf", True),
                ("split-plain", "zstd", 4000, "-gsplit-dwarf", True),
            ]
        pump_protocols = [("lzo", "lzo,cpp", 3, 6000)]
        if "Zstd compression support" in version:
            pump_protocols.append(("zstd", "zstd,cpp", 5000, 6001))
        for codec, host_flags, plain, split in pump_protocols:
            modes += [
                ("driver-prefix-" + codec, host_flags, plain,
                 "-B -gsplit-dwarf", False),
                ("joined-prefix-" + codec, host_flags, plain,
                 "-B-gsplit-dwarf", False),
                ("prefix-then-split-" + codec, host_flags, split,
                 "-B -gsplit-dwarf -gsplit-dwarf", True),
            ]
        modes += [
            ("long-prefix", "lzo,cpp", 3,
             "--prefix -gsplit-dwarf", False),
            ("framework-path", "lzo,cpp", 3,
             "-F -gsplit-dwarf", False),
            ("sysroot-path", "lzo,cpp", 3,
             "-isysroot -gsplit-dwarf", False),
            ("long-sysroot-path", "lzo,cpp", 3,
             "--sysroot -gsplit-dwarf", False),
        ]
        checked = 0
        for compiler in ("gcc", "clang"):
            if not shutil.which(compiler):
                continue
            cases = list(modes)
            if compiler == "clang":
                cases += [
                    ("single", "lzo,cpp", 3, "-gsplit-dwarf=single", False),
                    ("resource-path", "lzo,cpp", 3,
                     "-resource-dir -gsplit-dwarf", False),
                ]
            for label, host_flags, protocol, options, want_dwo in cases:
                os.environ["DISTCC_HOSTS"] = "127.0.0.1:%d,%s" % (
                    self.server_port, host_flags
                )
                prefix = Path.cwd() / ("%s-%s" % (compiler, label))
                self.compile_fixture(Path(str(prefix) + "-local"), compiler,
                                     options, False, True)
                remote = Path(str(prefix) + "-remote")
                offset = Path(self.daemon_logfile).stat().st_size
                filename = self.compile_fixture(remote, compiler, options,
                                                True, True)
                self.check_dwo(remote, want_dwo)
                self.check_remote_job(offset, filename, protocol)
                checked += 1
        self.assert_(checked > 0, "no split-DWARF compiler exercised")


# What: Tests compiler-named output with fallback disabled.
# Why: DDWO cannot return arbitrary auxiliary filenames.
# From: #398, #527
class SplitDwarfCustomOutput_Case(SplitDwarfCase):
    # What: Verifies the explicit local compilation route.
    # Why: A remote success can still silently lose debug.
    # From: #398, #527
    def runtest(self):
        if not shutil.which("gdb"):
            raise comfychair.NotRunError("GDB is not available")
        cases = [
            ("gcc", "dumpdir", "-dumpdir prefix-"),
            ("gcc", "dumpbase", "-dumpbase alternate"),
            ("clang", "dumpdir", "-dumpdir prefix-"),
        ]
        checked = 0
        for compiler, label, options in cases:
            if not shutil.which(compiler):
                continue
            case = Path.cwd() / (compiler + "-" + label)
            self.check_local_job(case, compiler, "-gsplit-dwarf " + options,
                                 "custom split-DWARF output; must be local")
            checked += 1
        self.assert_(checked > 0, "no compiler with named output exercised")


# What: Covers driver-dependent split flag operands.
# Why: GCC and Clang assign different roles to the words.
# From: #398, #527
class SplitDwarfFamilyOperand_Case(SplitDwarfCase):
    # What: Checks both native outcomes and the local route.
    # Why: The same argv can select different debug modes.
    # From: #398, #527
    def runtest(self):
        if not shutil.which("gdb"):
            raise comfychair.NotRunError("GDB is not available")
        checked = 0
        for compiler in ("clang", "gcc"):
            if not shutil.which(compiler):
                continue
            for arg in ("-dumpbase", "-dumpbase-ext"):
                tag = compiler + arg
                options = arg + " -gsplit-dwarf"
                native = Path.cwd() / (tag + "-native")
                distcc = Path.cwd() / (tag + "-distcc")
                self.compile_fixture(native, compiler, options, False, True)
                want_dwo = compiler == "clang"
                self.check_dwo(native, want_dwo)
                self.check_local_job(
                    distcc, compiler, options,
                    "ambiguous split-DWARF operand; must be local", want_dwo,
                )
                checked += 1
        self.assert_(checked > 0, "no split-DWARF compiler exercised")


if __name__ == "__main__":
    testdistcc._server_options = ",lzo,cpp"
    comfychair.main([SplitDwarfDebugger_Case, SplitDwarfCustomOutput_Case,
                     SplitDwarfFamilyOperand_Case])
