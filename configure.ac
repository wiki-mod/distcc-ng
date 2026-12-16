dnl Process this file with autoconf to produce a configure script

#		"We are ugly but we have the music"
#			-- Leonard Cohen
#
# http://jerkcity.com/jerkcity1335.html

# This is the configure script for distcc.
# Copyright (C) 2002, 2003, 2004 by Martin Pool

# As of 0.6cvs, distcc no longer uses automake, only autoconf.
AC_PREREQ([2.71])
AC_INIT([distcc-ng],[3.7.0-NG],[https://github.com/wiki-mod/distcc-ng/issues])

AC_CONFIG_HEADERS(src/config.h)

# What: Give the executable a build-specific version.
# Why: Only a clean exact tag may use a bare version.
distcc_build_version="$PACKAGE_VERSION+dev.unknown"
distcc_git_source=no
distcc_release_commit=
if command -v git >/dev/null 2>&1 &&
   distcc_srcroot=$(cd "$srcdir" && pwd -P) &&
   distcc_gitroot=$(git -C "$distcc_srcroot" rev-parse --show-toplevel 2>/dev/null) &&
   test "$distcc_gitroot" = "$distcc_srcroot"; then
    distcc_git_source=yes
fi
if test "$distcc_git_source" = yes &&
   distcc_head=$(git -C "$distcc_srcroot" rev-parse --verify HEAD) &&
   distcc_short=$(git -C "$distcc_srcroot" rev-parse --short=12 HEAD) &&
   distcc_status=$(git -C "$distcc_srcroot" status --porcelain --untracked-files=normal); then
    distcc_build_version="$PACKAGE_VERSION+dev.$distcc_short"
    # What: Exclude configure's one transient file.
    # Why: The Git status runs while confdefs.h exists.
    if test "$(pwd -P)" = "$distcc_srcroot" && test "$distcc_status" = '?? confdefs.h'; then
        distcc_status=
    fi
    if test -n "$distcc_status"; then
        distcc_build_version="$distcc_build_version.dirty"
    elif ! git -C "$distcc_srcroot" symbolic-ref --quiet HEAD >/dev/null 2>&1 &&
         distcc_tag=$(git -C "$distcc_srcroot" rev-parse --verify "refs/tags/v$PACKAGE_VERSION^{commit}" 2>/dev/null) &&
         test "$distcc_head" = "$distcc_tag"; then
        distcc_build_version="$PACKAGE_VERSION"
        distcc_release_commit="$distcc_head"
    fi
fi
AC_ARG_VAR([DISTCC_BUILD_IDENTITY], [Version from the trusted outer build])
AC_ARG_VAR([DISTCC_RELEASE_COMMIT], [Verified commit for an exported release build])
AS_IF([test -n "$DISTCC_BUILD_IDENTITY"], [
    case "$DISTCC_BUILD_IDENTITY" in
      *[[!0-9A-Za-z.+_-]]*) AC_MSG_ERROR([invalid build identity]) ;;
      "$PACKAGE_VERSION")
        if test "$distcc_git_source" = yes; then
            test "$distcc_build_version" = "$PACKAGE_VERSION" ||
                AC_MSG_ERROR([release identity contradicts the source checkout])
            if test -n "$DISTCC_RELEASE_COMMIT" &&
               test "$DISTCC_RELEASE_COMMIT" != "$distcc_release_commit"; then
                AC_MSG_ERROR([release commit contradicts the source checkout])
            fi
        else
            if ! printf '%s\n' "$DISTCC_RELEASE_COMMIT" |
                LC_ALL=C grep -Exq '([[0-9a-f]]{40}|[[0-9a-f]]{64})'; then
                AC_MSG_ERROR([exported release build requires a verified source commit])
            fi
            distcc_release_commit="$DISTCC_RELEASE_COMMIT"
            distcc_build_version="$PACKAGE_VERSION"
        fi
        ;;
      "$PACKAGE_VERSION"+dev.*)
        distcc_release_commit=
        distcc_build_version="$DISTCC_BUILD_IDENTITY" ;;
      *) AC_MSG_ERROR([build identity disagrees with package version]) ;;
    esac
])
AC_SUBST([DISTCC_BUILD_VERSION], [$distcc_build_version])
AC_SUBST([DISTCC_RELEASE_COMMIT], [$distcc_release_commit])
AC_DEFINE_UNQUOTED([DISTCC_BUILD_VERSION], ["$distcc_build_version"],
                   [Version displayed by executables])

AC_CANONICAL_HOST
AC_MSG_CHECKING([if the host system type is Linux])
is_linux_host=no
case "${host_os}" in
linux*)
	AC_MSG_RESULT(yes)
	AC_DEFINE(HAVE_LINUX, 1, [Define to 1 if the host system type is Linux.])
	is_linux_host=yes
	;;
*)
	AC_MSG_RESULT(no)
	;;
esac

# FreeBSD installs its version of libpopt into /usr/local/, but does
# not put that on the default library and header path.
# Solaris doesn't even ship libpopt.  We used to add that path if
# building on *bsd*, but bje points out that will break
# cross-compilation, and it's kind of ugly anyhow.  Anyhow, you can
# either set CPPFLAGS and LDFLAGS when running configure, or use
# --with-extra-foo.

# Check for socklen_t, and do something appropriate on systems
# that don't have it.
AC_CHECK_TYPE([socklen_t], ,[
	AC_MSG_CHECKING([for socklen_t equivalent])
	AC_CACHE_VAL([dcc_cv_socklen_t_equiv],
	[
	# Systems have either "struct sockaddr{,_in} *" or
	# "void *" as the second argument to getpeername
	dcc_cv_socklen_t_equiv=
	for arg2 in "struct sockaddr_in" "struct sockaddr" void; do
		for t in int size_t unsigned long "unsigned long"; do
			AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[
#include <sys/types.h>
#include <sys/socket.h>

int getpeername (int, $arg2 *, $t *);
]], [[
$t len;
getpeername(0,0,&len);
]])],[
	dcc_cv_socklen_t_equiv="$t"
	break
],[])
		done
	done

	if test "x$dcc_cv_socklen_t_equiv" = x; then
		AC_MSG_ERROR([Cannot find a type to use in place of socklen_t])
	fi
	])
	AC_MSG_RESULT($dcc_cv_socklen_t_equiv)
	AC_DEFINE_UNQUOTED(socklen_t, $dcc_cv_socklen_t_equiv,
		[type to use in place of socklen_t if not defined])],
	[#include <sys/types.h>
#include <sys/socket.h>])

dnl Android requires -llog for printf and friends
dnl and will only run position independent executables
AC_MSG_CHECKING([if building on Android])
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[]], [[
  #ifdef __BIONIC__
  int ok;
  (void)ok;
  #else
  choke me
  #endif]])],[AC_MSG_RESULT(yes)
 LDFLAGS="$LDFLAGS -llog -pie"],[AC_MSG_RESULT(no)])

# TODO: Handle program transform rules by autoconf.

### Checks for configure options

AC_ARG_ENABLE(pump-mode,
	AS_HELP_STRING([--disable-pump-mode],[include server support (pump mode), requires python]),
		[pump_mode=${enableval}], [pump_mode=yes])

# The include server (pump mode) is implemented in Python, so only probe
# for a Python interpreter when pump mode is actually going to be built;
# otherwise --disable-pump-mode would still fail/hang on a system with no
# Python at all, defeating the point of the flag.
if test "x${pump_mode}" = xyes; then
	AM_PATH_PYTHON([3.1],,[:])
	AC_ARG_VAR(PYTHON, [Python interpreter])
	AC_SUBST(PYTHON_RELATIVE_LIB)
fi

# What: opt-out toggle for split-DWARF support in pump mode (protocols
# DCC_VER_6000/6001, src/split_dwarf.c).
# Why: pure protocol code with no external dependency, so it follows the
# --disable-pump-mode toggle pattern, not the --with-X auto-detect one; the
# Zstd variant (6001) stays additionally gated by HAVE_ZSTD.
# From: Issue #398
AC_ARG_ENABLE(split-dwarf-pump,
	AS_HELP_STRING([--disable-split-dwarf-pump],[return server-produced external split-DWARF (.dwo) files in pump mode]),
		[split_dwarf_pump=${enableval}], [split_dwarf_pump=yes])
if test "x${split_dwarf_pump}" = xyes; then
	AC_DEFINE([HAVE_SPLIT_DWARF_PUMP], [1], [Define to 1 if split-DWARF support in pump mode (protocols 6000/6001) is enabled.])
fi

AC_ARG_ENABLE(rfc2553,
	AS_HELP_STRING([--enable-rfc2553],[use getaddrinfo, getnameinfo, etc]))

if test x"$enable_rfc2553" = xyes
then
    AC_DEFINE(ENABLE_RFC2553,1,[use getaddrinfo(), getnameinfo(), etc])
fi

AC_ARG_WITH(gtk,
        AS_HELP_STRING([--with-gtk],[build GTK+-based monitor]))
if test x"$with_gtk" = xyes
then
    GNOME_BIN=distccmon-gnome
    AC_DEFINE(WITH_GTK,1,[Use GTK+])
fi

AC_ARG_ENABLE(profile,
        AS_HELP_STRING([--enable-profile],[turn on gprof]))

if test x"$enable_profile" = xyes
then
    CFLAGS="$CFLAGS -pg -g"
fi

AC_ARG_ENABLE(Werror,
        AS_HELP_STRING([--disable-Werror],[don't use gcc's -Werror option when building]))

# Now get the package configuration information for whatever packages
# we need.  It's faster to just do it once during configuration.
if test "x${with_gtk}" = xyes
then
    GNOME_PACKAGES="gtk+-3.0"
else
    GNOME_PACKAGES=""
fi

for pkg in $GNOME_PACKAGES
do
    AC_MSG_CHECKING([version of $pkg])
    if gnomevers=`pkg-config --modversion $pkg`
    then
        AC_MSG_RESULT($gnomevers)
    else
        AC_MSG_ERROR([$pkg was not found by pkg-config])
    fi
done

if test x${with_gtk} = xyes
then
    INSTALL_GNOME="install-gnome-data"
    UNINSTALL_GNOME="uninstall-gnome-data"
    AC_MSG_CHECKING([GNOME/GTK+ cflags])
    GNOME_CFLAGS="`pkg-config --cflags $GNOME_PACKAGES`" || AC_MSG_ERROR([failed to get cflags])
    AC_MSG_RESULT([${GNOME_CFLAGS}])

    AC_MSG_CHECKING([GNOME/GTK+ libraries])
    GNOME_LIBS="`pkg-config --libs $GNOME_PACKAGES`" || AC_MSG_ERROR([failed to get libs])
    AC_MSG_RESULT([${GNOME_LIBS}])
fi

AC_SUBST(GNOME_PACKAGES)
AC_SUBST(GNOME_CFLAGS)
AC_SUBST(GNOME_LIBS)
AC_SUBST(INSTALL_GNOME)
AC_SUBST(UNINSTALL_GNOME)

PKG_PROG_PKG_CONFIG

AC_ARG_WITH(zstd,
        AS_HELP_STRING([--with-zstd], [build with zstd compression]))

HAVE_ZSTD=
if test x"$with_zstd" != xno; then
    PKG_CHECK_MODULES([ZSTD], [libzstd >= 1],
                      [have_zstd_pkg=yes],
                      [have_zstd_pkg=no])
    if test x"$have_zstd_pkg" = xyes; then
        save_CPPFLAGS="$CPPFLAGS"
        CPPFLAGS="$CPPFLAGS $ZSTD_CFLAGS"
        AC_CHECK_HEADERS([zstd.h], [have_zstd_header=yes], [have_zstd_header=no])
        CPPFLAGS="$save_CPPFLAGS"
    else
        have_zstd_header=no
    fi

    if test x"$have_zstd_pkg" = xyes -a x"$have_zstd_header" = xyes; then
        AC_DEFINE([HAVE_ZSTD], [1], [Define to 1 if zstd support is enabled.])
        CFLAGS="$CFLAGS $ZSTD_CFLAGS"
        LIBS="$LIBS $ZSTD_LIBS"
        HAVE_ZSTD=1
    elif test x"$with_zstd" = xyes; then
        AC_MSG_ERROR([Cannot find zstd])
    else
        AC_MSG_NOTICE([zstd support disabled])
    fi
fi
AC_SUBST(HAVE_ZSTD)

dnl distccd sandboxes the compiler processes it forks/execs on behalf of
dnl remote (potentially malicious) clients using a Linux seccomp syscall
dnl denylist, if libseccomp is available. Linux-only (see is_linux_host
dnl above); optional everywhere, matching the zstd pattern above, so this
dnl never becomes a hard build dependency (see doc/compatibility-policy.md).
AC_ARG_WITH(seccomp,
        AS_HELP_STRING([--with-seccomp], [sandbox distccd's compiler child processes with a Linux seccomp filter (requires libseccomp)]))

HAVE_SECCOMP=
if test x"$is_linux_host" = xyes -a x"$with_seccomp" != xno; then
    PKG_CHECK_MODULES([SECCOMP], [libseccomp >= 2.4],
                      [have_seccomp_pkg=yes],
                      [have_seccomp_pkg=no])
    if test x"$have_seccomp_pkg" = xyes; then
        save_CPPFLAGS="$CPPFLAGS"
        CPPFLAGS="$CPPFLAGS $SECCOMP_CFLAGS"
        AC_CHECK_HEADERS([seccomp.h], [have_seccomp_header=yes], [have_seccomp_header=no])
        CPPFLAGS="$save_CPPFLAGS"
    else
        have_seccomp_header=no
    fi

    if test x"$have_seccomp_pkg" = xyes -a x"$have_seccomp_header" = xyes; then
        AC_DEFINE([HAVE_SECCOMP], [1], [Define to 1 if the Linux libseccomp compiler sandbox is enabled.])
        CFLAGS="$CFLAGS $SECCOMP_CFLAGS"
        LIBS="$LIBS $SECCOMP_LIBS"
        HAVE_SECCOMP=1
    elif test x"$with_seccomp" = xyes; then
        AC_MSG_ERROR([Cannot find libseccomp])
    else
        AC_MSG_NOTICE([libseccomp not found -- distccd will run remote compiles without a seccomp sandbox])
    fi
elif test x"$with_seccomp" = xyes; then
    AC_MSG_ERROR([--with-seccomp requested but the seccomp sandbox is Linux-only])
fi
AC_SUBST(HAVE_SECCOMP)

dnl Checks for programs
AC_PROG_CC

# AC_PROG_CC defaults CFLAGS to "-g -O2" when the caller did not already
# set CFLAGS before this macro ran. Bump that default to -O3 everywhere
# (dev builds, CI, and packaged releases alike) rather than reserving the
# higher optimization level for a separate release-only build path -- a
# deliberate maintainer decision, not an oversight, made after a real
# -O2-vs-O3 comparison build. Only the literal "-O2" substring is
# replaced, so an explicit CFLAGS="-O1 ..." (or any other caller-supplied
# optimization level) passed to ./configure is left alone rather than
# silently overridden.
case "$CFLAGS" in
    *-O2*) CFLAGS=`echo "$CFLAGS" | sed -e 's/-O2/-O3/'` ;;
esac

WERROR_CFLAGS=""
PYTHON_CFLAGS=""
if test x"$GCC" = xyes
then
    CFLAGS="$CFLAGS -MD \
-W -Wall -Wimplicit \
-Wshadow -Wpointer-arith -Wcast-align -Wwrite-strings \
-Waggregate-return -Wstrict-prototypes -Wmissing-prototypes \
-Wnested-externs -Wmissing-declarations"

    # -Wuninitialized requires -O
    case "$CFLAGS" in "-O"*|*" -O"*)
        CFLAGS="$CFLAGS -Wuninitialized"
        ;;
    esac
    # Would like -Wunreachable-code here, but it generates too many false
    # positives.

    # We want warnings to be treated as errors,
    # unless the --disable-Werror configure option was used.
    # Note that we can't include this in CFLAGS,
    # because that would affect the configure tests,
    # causing some of the tests to fail when they should succeed.
    if test x"$enable_Werror" != xno
    then
      WERROR_CFLAGS="-Werror"
	  # -Wp,-U_FORTIFY_SOURCE is to turn off _FORTIFY_SOURCE on systems where
	  # it's in the Python Makefile (and hence inherited by us).
	  # -Werror -D_FORTIFY_SOURCE gives compiler errors for some distcc routines that
	  # ignore the return value from libc functions (like getcwd).
	  # That would cause this code to not compile, which is no good.
	  PYTHON_CFLAGS="-Wp,-U_FORTIFY_SOURCE"
    fi

    # Additional flags for compiling Python extension modules.
    # We disable -Wmissing-prototypes and -Wmissing-declarations,
    # which don't apply to python extensions (it exports global fns via a
    # pointer), and -Wwrite-strings, which just had too many false
    # positives (for Python 2.2, anyway; looks like these may be fixed
    # in Python 2.5).
    PYTHON_CFLAGS="$PYTHON_CFLAGS -Wno-missing-prototypes -Wno-missing-declarations \
-Wno-write-strings"

    AC_MSG_NOTICE([Adding gcc options: $CFLAGS])
fi
AC_SUBST(WERROR_CFLAGS)
AC_SUBST(PYTHON_CFLAGS)
AC_SEARCH_LIBS([strerror],[cposix])


# Apple's OS X gcc has a cpp-precomp "feature" that breaks standard
# variadic macros.  If we can disable it, do so.


# This is needed for our included version of lzo.
CPPFLAGS="$CPPFLAGS -DMINILZO_HAVE_CONFIG_H"

CPPFLAGS="$CPPFLAGS -DHAVE_CONFIG_H"

# Needed to get various GNU-only functions.  They're all autodetected
# by configure so we can cope without them, but we want them if they're
# there.
CPPFLAGS="$CPPFLAGS -D_GNU_SOURCE"

AC_PROG_MAKE_SET
AC_PROG_INSTALL

AC_C_INLINE
AC_C_BIGENDIAN

########################################################################
### Checks for header files

AC_CHECK_HEADERS([unistd.h sys/types.h sys/sendfile.h])
AC_CHECK_HEADERS([ctype.h sys/resource.h sys/socket.h sys/select.h])
AC_CHECK_HEADERS([netinet/in.h], [], [],
[#if HAVE_SYS_TYPES_H
# include <sys/types.h>
#endif
])
AC_CHECK_HEADERS([arpa/nameser.h], [], [],
[#if HAVE_SYS_TYPES_H
# include <sys/types.h>
#endif
])
AC_CHECK_HEADERS([resolv.h], [], [],
[#if HAVE_SYS_TYPES_H
# include <sys/types.h>
#endif
#if HAVE_NETINET_IN_H
# include <netinet/in.h>
#endif
#if HAVE_ARPA_NAMESER_H
# include <arpa/nameser.h>
#endif
])

AC_CHECK_HEADERS([float.h mcheck.h alloca.h sys/mman.h sys/loadavg.h])
AC_CHECK_HEADERS([elf.h])
AC_CHECK_HEADERS([fnmatch.h])

dnl What: libelf is required wherever <elf.h> exists; it is the only
dnl   implementation of dcc_fix_debug_info() (src/fix_debug_info.c).
dnl Why: The pump-mode debug-path rewrite has no other implementation,
dnl   so an ELF build without libelf would silently lose it.
dnl From: Issue #671
AC_ARG_WITH(libelf,
        AS_HELP_STRING([--with-libelf], [rewrite ELF debug-info paths via libelf (elfutils); required on ELF platforms]))

HAVE_LIBELF=
if test x"$ac_cv_header_elf_h" = xyes && test x"$with_libelf" = xno; then
    AC_MSG_ERROR([--without-libelf is not supported on ELF platforms: libelf (elfutils) is required for the pump-mode debug-info rewrite])
fi
if test x"$with_libelf" != xno; then
    PKG_CHECK_MODULES([LIBELF], [libelf],
                      [have_libelf_pkg=yes],
                      [have_libelf_pkg=no])
    if test x"$have_libelf_pkg" = xyes; then
        save_CPPFLAGS="$CPPFLAGS"
        save_LIBS="$LIBS"
        CPPFLAGS="$CPPFLAGS $LIBELF_CFLAGS"
        LIBS="$LIBS $LIBELF_LIBS"
        AC_CHECK_HEADERS([libelf.h gelf.h], [], [have_libelf_pkg=no])
        dnl What: Probes for elf_compress/elf_compress_gnu directly.
        dnl Why: Both are elfutils-specific; no minimum version is
        dnl   verified, so a real function check is used, not a guess.
        dnl From: Issue #398
        AC_CHECK_FUNCS([elf_compress elf_compress_gnu], [], [have_libelf_pkg=no])
        CPPFLAGS="$save_CPPFLAGS"
        LIBS="$save_LIBS"
    fi

    dnl What: Three outcomes -- rewrite enabled, hard error, or a notice.
    dnl Why: Only a platform without <elf.h> may build without libelf.
    dnl From: Issue #671
    if test x"$have_libelf_pkg" = xyes; then
        AC_DEFINE([HAVE_LIBELF], [1], [Define to 1 if a libelf providing elf_compress is available for the compressed-ELF debug-info fix.])
        CFLAGS="$CFLAGS $LIBELF_CFLAGS"
        LIBS="$LIBS $LIBELF_LIBS"
        HAVE_LIBELF=1
    elif test x"$with_libelf" = xyes || test x"$ac_cv_header_elf_h" = xyes; then
        AC_MSG_ERROR([Cannot find a libelf providing elf_compress (elfutils); install libelf-dev (Debian/Ubuntu), elfutils-libelf-devel (Fedora/RHEL) or elfutils-dev (Alpine)])
    else
        AC_MSG_NOTICE([no <elf.h> and no libelf -- not an ELF platform, debug-info paths are not rewritten])
    fi
fi
AC_SUBST(HAVE_LIBELF)

######################################################################
dnl Checks for types

AC_CHECK_TYPES([in_port_t, in_addr_t], , ,
	       [
#if HAVE_SYS_TYPES_H
# include <sys/types.h>
#endif
#if HAVE_SYS_SOCKET_H
# include <sys/socket.h>
#endif
#if HAVE_NETINET_IN_H
# include <netinet/in.h>
#endif
#if HAVE_ARPA_NAMESER_H
# include <arpa/nameser.h>
#endif
])



########################################################################
### Checks for libraries.

# The following test taken from the cvs sources via Samba:
# If we can't find connect, try looking in -lsocket, -lnsl, and -linet.
# The Irix 5 libc.so has connect and gethostbyname, but Irix 5 also has
# libsocket.so which has a bad implementation of gethostbyname (it
# only looks in /etc/hosts), so we only look for -lsocket if we need
# it.
AC_SEARCH_LIBS(gethostent, [nsl])
AC_SEARCH_LIBS(setsockopt, [socket])
AC_SEARCH_LIBS(hstrerror, [resolv])
AC_SEARCH_LIBS(inet_aton, [resolv])

# What: Falls back to the bundled popt/ (wiki-mod/popt-ng) when no system
#   libpopt is found; --with-system-popt/--without-system-popt override
#   the choice either way.
# Why: Minimal containers, embedded/cross-compilation environments, and
#   older distros often lack a packaged popt at all.
# From: PR #504
AC_ARG_WITH([system-popt],
	AS_HELP_STRING([--without-system-popt],
		[do not use system libpopt even if present; always build the bundled copy. The default, with neither flag given, is to auto-detect and fall back to the bundled copy if no system libpopt >= 1.7 is found.]))

have_system_popt=no
BUILD_POPT=
POPT_INCLUDES=
if test x"$with_system_popt" != xno; then
    PKG_CHECK_MODULES(POPT, [popt >= 1.7], [have_system_popt=yes], [have_system_popt=no])
    if test x"$have_system_popt" != xyes -a x"$with_system_popt" = xyes; then
        AC_MSG_ERROR([--with-system-popt was given, but no system libpopt >= 1.7 was found via pkg-config])
    fi
fi

if test x"$have_system_popt" = xyes; then
    AC_MSG_NOTICE([using system libpopt])
else
    AC_MSG_NOTICE([system libpopt not found (or disabled); building bundled popt from $srcdir/popt instead])
    # POPT_CFLAGS/POPT_LIBS are set by PKG_CHECK_MODULES above when it
    # succeeds; when it doesn't run (or fails), make sure they're empty
    # rather than leftover/undefined, since the bundled copy needs neither
    # a system -I path nor a -lpopt.
    POPT_CFLAGS=
    POPT_LIBS=
    POPT_INCLUDES='-I"$(srcdir)/popt"'
    # popt_OBJS gets appended to distccd's object list (see Makefile.in).
    BUILD_POPT='$(popt_OBJS)'
    # The vendored popt-1.19 tree (see popt/README.popt) uses a handful of
    # additional HAVE_* feature macros beyond what this fork already
    # detects below for its own sources -- all guarded by #ifdef in popt's
    # own code, so their absence only disables the associated optional
    # feature (e.g. glob(3)-based config-directory wildcard expansion, or
    # stdalign.h-based struct alignment) rather than breaking the build.
    # HAVE_ICONV is deliberately NOT probed for here: enabling it can pull
    # in -liconv as a new link-time dependency on platforms where iconv
    # isn't part of the base C library (macOS/BSD), which doc/compatibility
    # -policy.md's "no new hard dependency" rule asks to avoid -- see
    # popt/README.popt's "NLS" section for the full rationale.
    AC_CHECK_HEADERS([glob.h langinfo.h stdalign.h])
    AC_CHECK_FUNCS([stpcpy secure_getenv __secure_getenv srandom glob_pattern_p mbsrtowcs])
fi
AC_SUBST(POPT_CFLAGS)
AC_SUBST(POPT_LIBS)
AC_SUBST(POPT_INCLUDES)
AC_SUBST(BUILD_POPT)

########################################################################
# Checks for library functions, using libraries discovered above

# The line below was commented out: it should not be necessary for the
# AC_CHECK_FUNCS, which link against libraries on the host. For the subsequent
# explicit compilation tests below, no distcc libraries are used.
# TODO(klarlund): remove the line.

# CPPFLAGS="$CPPFLAGS -I$srcdir/src"

AC_CHECK_FUNCS([getpagesize])
AC_CHECK_FUNCS([sendfile setsid flock lockf hstrerror strerror setuid setreuid])
AC_CHECK_FUNCS([getuid geteuid mcheck wait4 wait3 waitpid setgroups])
AC_CHECK_FUNCS([snprintf vsnprintf vasprintf asprintf getcwd getwd mkdtemp])
AC_CHECK_FUNCS([getrusage strsignal gettimeofday])
AC_CHECK_FUNCS([getaddrinfo getnameinfo inet_ntop inet_ntoa])
AC_CHECK_FUNCS([strndup strsep mmap strlcpy])

AC_CHECK_FUNCS([getloadavg])
AC_CHECK_FUNCS([getline])

AC_CHECK_FUNCS([fstatat])

AC_CHECK_DECLS([snprintf, vsnprintf, vasprintf, asprintf, strndup])

AC_MSG_CHECKING([if mmap() supports MAP_FAILED])
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[
#include <stddef.h>
#ifdef HAVE_SYS_MMAN_H
#  include <sys/mman.h>
#endif]], [[
#ifdef HAVE_MMAP
if (mmap (NULL, 0, 0, 0, 0, 0) == MAP_FAILED)
	return 0;
#else
#error mmap unavailable
#endif]])],[AC_MSG_RESULT(yes)],[
	AC_MSG_RESULT(no)
	AC_DEFINE([MAP_FAILED], [(void *)-1L],
	[Define if MAP_FAILED constant not available])
])

dnl
dnl Test if the preprocessor understand vararg macros
dnl
AC_MSG_CHECKING([for vararg macro support])
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#define func(a, b...) do { } while (0)]], [[func("a"); func("a", "b"); func("a", "b", "c")]])],[AC_MSG_RESULT(yes)
 AC_DEFINE(HAVE_VARARG_MACROS, , [Define if your cpp has vararg macros])],[AC_MSG_RESULT(no)])

AC_CACHE_CHECK([for va_copy],dcc_cv_HAVE_VA_COPY,[
AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <stdarg.h>
va_list ap1,ap2;]], [[va_copy(ap1,ap2);]])],[dcc_cv_HAVE_VA_COPY=yes],[dcc_cv_HAVE_VA_COPY=no])])
if test x"$dcc_cv_HAVE_VA_COPY" = x"yes"; then
    AC_DEFINE(HAVE_VA_COPY,1,[Whether va_copy() is available])
fi
AC_CACHE_CHECK([for __va_copy],dcc_cv_HAVE_UNDERSCORE_UNDERSCORE_VA_COPY,[
AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <stdarg.h>
va_list ap1,ap2;]], [[__va_copy(ap1,ap2);]])],[dcc_cv_HAVE_UNDERSCORE_UNDERSCORE_VA_COPY=yes],[dcc_cv_HAVE_UNDERSCORE_UNDERSCORE_VA_COPY=no])])
if test x"$dcc_cv_HAVE_UNDERSCORE_UNDERSCORE_VA_COPY" = x"yes"; then
    AC_DEFINE(HAVE_UNDERSCORE_UNDERSCORE_VA_COPY,1,[Whether __va_copy() is available])
fi

AC_CACHE_CHECK([for C99 vsnprintf],rsync_cv_HAVE_C99_VSNPRINTF,[
AC_RUN_IFELSE([AC_LANG_SOURCE([[
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <stdarg.h>
static int foo(const char *format, ...) {
       va_list ap;
       int len;
       char buf[5];

       va_start(ap, format);
       len = vsnprintf(0, 0, format, ap);
       va_end(ap);
       if (len != 5) return 1;

       if (snprintf(buf, 3, "hello") != 5 || strcmp(buf, "he") != 0) return 1;

       return 0;
}
int main() { return foo("hello"); }
]])],[rsync_cv_HAVE_C99_VSNPRINTF=yes],[rsync_cv_HAVE_C99_VSNPRINTF=no],[rsync_cv_HAVE_C99_VSNPRINTF=cross])])
if test x"$rsync_cv_HAVE_C99_VSNPRINTF" = x"yes"; then
    AC_DEFINE(HAVE_C99_VSNPRINTF, 1, [define if vsnprintf is C99 compliant])
fi


AC_CACHE_CHECK([for working socketpair],rsync_cv_HAVE_SOCKETPAIR,[
AC_RUN_IFELSE([AC_LANG_SOURCE([[
#include <sys/types.h>
#include <sys/socket.h>

int main() {
       int fd[2];
       return (socketpair(AF_UNIX, SOCK_STREAM, 0, fd) != -1) ? 0 : 1;
}]])],[rsync_cv_HAVE_SOCKETPAIR=yes],[rsync_cv_HAVE_SOCKETPAIR=no],[rsync_cv_HAVE_SOCKETPAIR=cross])])
if test x"$rsync_cv_HAVE_SOCKETPAIR" = x"yes"; then
    AC_DEFINE(HAVE_SOCKETPAIR, 1, [define if you have a working socketpair])
fi

dnl Checks for structures
AC_CHECK_MEMBER([struct sockaddr_storage.ss_family],
    AC_DEFINE(HAVE_SOCKADDR_STORAGE, 1, [define if you have struct sockaddr_storage]),,
    [#include <sys/socket.h>])

AC_ARG_WITH(avahi,
        AS_HELP_STRING([--without-avahi],[build without avahi]))

dnl check for avahi
if test x"$with_avahi" != xno; then
    PKG_CHECK_MODULES(AVAHI, [avahi-client >= 0.6],
    [AC_DEFINE(HAVE_AVAHI, 1, [defined if Avahi is available])
    CFLAGS="$CFLAGS $AVAHI_CFLAGS"
    LIBS="$LIBS $AVAHI_LIBS"
    ZEROCONF_COMMON_OBJS="src/zeroconf.o src/gcc-id.o"
    ZEROCONF_DISTCC_OBJS=""
    ZEROCONF_DISTCCD_OBJS="src/zeroconf-reg.o"],
    [ZEROCONF_COMMON_OBJS=""
    ZEROCONF_DISTCC_OBJS=""
    ZEROCONF_DISTCCD_OBJS=""])
    AC_SUBST(ZEROCONF_COMMON_OBJS)
    AC_SUBST(ZEROCONF_DISTCC_OBJS)
    AC_SUBST(ZEROCONF_DISTCCD_OBJS)
fi

AUTH_COMMON_OBJS=""
AUTH_DISTCC_OBJS=""
AUTH_DISTCCD_OBJS=""

#check for GSS-API
AC_ARG_WITH([auth],
	    [AS_HELP_STRING([--with-auth],
	    [provide mutual authentication services via the GSS-API])])

if test x"$with_auth" = xyes; then
        AC_SEARCH_LIBS([gss_init_sec_context],
                        [gssapi gssapi_krb5 gss],
	                AC_DEFINE(HAVE_GSSAPI, 1, [Define if the GSS_API is available])
	                AUTH_COMMON_OBJS="src/auth_common.o"
	                AUTH_DISTCC_OBJS="src/auth_distcc.o"
	                AUTH_DISTCCD_OBJS="src/auth_distccd.o",
	                AC_MSG_FAILURE([--with-auth was given but no GSS-API library found])
	                AUTH_COMMON_OBJS=""
                        AUTH_DISTCC_OBJS=""
                        AUTH_DISTCCD_OBJS="")
fi

AC_SUBST(AUTH_COMMON_OBJS)
AC_SUBST(AUTH_DISTCC_OBJS)
AC_SUBST(AUTH_DISTCCD_OBJS)

dnl ##### Output
AC_SUBST(CFLAGS)
AC_SUBST(LDFLAGS)
AC_SUBST(CPPFLAGS)
AC_SUBST(GNOME_BIN)


# Sometimes canonical triples as used by configure differ from GCC ones
# x86: configure: x86_64-pc-linux-gnu, GCC: x86_64-linux-gnu
# ALT Linux: configure: ${arch}-alt-linux-gnu, GCC: ${arch}-alt-linux
# Therefore ask the compiler for its triple
if test "x${GCC}" = xyes ; then
	native_compiler_triple=`$CC -dumpmachine`
fi
if test "x$native_compiler_triple" = "x"; then
	native_compiler_triple="$host"
fi
AC_MSG_NOTICE([Native compiler triple: $native_compiler_triple])

AC_DEFINE_UNQUOTED(NATIVE_COMPILER_TRIPLE, ["$native_compiler_triple"], [Native compiler triple])

AC_DEFINE_UNQUOTED(GNU_HOST, ["$host"], [Your gnu-style host triple])
# The '.stamp-conf' files force creation of the containing directories in the
# build tree.
AC_CONFIG_FILES([Makefile] lzo/.stamp-conf popt/.stamp-conf)
AC_CONFIG_FILES([pump], [chmod +x pump])
AC_OUTPUT


##### Finalization

# Display success, installation paths, and GPL licence statement.
echo ' '
${MAKE-make} showpaths
echo ' '
cat <<EOF

    $PACKAGE_NAME $PACKAGE_VERSION configured

    Copyright (C) 2002 - 2025 by Martin Pool
    Portions Copyright 2005 Google Inc.

    This program is free software; you can redistribute it and/or
    modify it under the terms of the GNU General Public License
    as published by the Free Software Foundation; either version 2
    of the License, or (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301,
    USA.

EOF
