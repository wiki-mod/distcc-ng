%define	RELEASE	1
%define rel     %{?CUSTOM_RELEASE} %{!?CUSTOM_RELEASE:%RELEASE}
%define	_prefix	/usr
%define _bindir %{_prefix}/bin
%define _datadir %{_prefix}/share
# What: Keep literal macros out of spec comments.
# Why: RPM expands macros even inside comments.
# From: #676
%define _docdir %{_datadir}/doc/%{name}
%define _libdir %{_prefix}/lib
%define _mandir %{_datadir}/man
%define _sysconfdir /etc
%define pump_python_version %{getenv:DISTCC_PACKAGE_PYTHON_VERSION}
%if "%{pump_python_version}" == ""
%{error:Configure packaging with Python before building the RPM}
%endif
%define pump_python %{_bindir}/python%{pump_python_version}
# What: Detect the installed legacy service backend.
# Why: Fedora's release file does not imply SysV.
# From: PR #702
%define has_legacy_sysv [ -x /sbin/chkconfig ] && [ -x /sbin/service ] && [ -x /bin/dnsdomainname ] && [ -r /etc/init.d/functions ] && [ -r /etc/sysconfig/network ]

Name: %NAME
Summary: Client side program for distributed C/C++ compilations.
# What: Use RPM-safe version and release fields.
# Why: RPM reserves hyphens as NVR separators.
# From: #37 #45 #46
Version: %VERSION
Release: %{rel}%{?VERSUFFIX:.%{VERSUFFIX}}
Group: Development/Languages
Url: https://github.com/wiki-mod/distcc-ng
License: GPL
Source: https://github.com/wiki-mod/distcc-ng/archive/refs/tags/v%{FULLVERSION}.tar.gz#/%{NAME}-%{FULLVERSION}.tar.gz
Distribution: Redhat 7 and above.
BuildRoot: %{_tmppath}/%{name}-buildroot
Prefix: %_prefix
Provides: distcc
# What: Require the versioned Pump interpreter.
# Why: The extension is tied to one Python ABI.
Requires: %{pump_python}
# What: Replace the distribution's distcc client.
# Why: Every version installs the same paths.
# From: #412 #437
Conflicts: distcc
Obsoletes: distcc
Obsoletes: crosstool-distcc distcc-include-server

%description
distcc is a program to distribute compilation of C or C++ code across several
machines on a network. distcc should always generate the same results as a
local compile, is simple to install and use, and is often two or more times
faster than a local compile.

%prep
# What: Unpack with the full source archive version.
# Why: The top-level directory retains the NG suffix.
# From: #47 #676
%setup -n %{NAME}-%{FULLVERSION}

%build
# What: Configure Pump's Python and disable sendfile.
# Why: Pin the module ABI; 32-bit sendfile can fail.
PYTHON="%{pump_python}" ac_cv_func_sendfile=no ac_cv_header_sys_sendfile_h=no ./configure \
  --prefix=%{_prefix} \
  --bindir=%{_bindir} \
  --sbindir=%{_sbindir} \
  --sysconfdir=%{_sysconfdir} \
  --datadir=%{_datadir} \
  --with-docdir=%{_docdir} \
  --mandir=%{_mandir} \
  --enable-rfc2553
# What: Request the Python installation file list.
# Why: The RPM file list must include Python modules.
make RPM_OPT_FLAGS="$RPM_OPT_FLAGS" \
     PYTHON_INSTALL_RECORD=python_install_record

%install
rm -rf $RPM_BUILD_ROOT
make DESTDIR=${RPM_BUILD_ROOT} PYTHON_INSTALL_RECORD=python_install_record install
# What: List bytecode cache directories as units.
# Why: RPM adds optimized bytecode after installation.
# From: #676
sed -i -e 's,/__pycache__/[^/]*\.pyc$,/__pycache__,' python_install_record
sort -u -o python_install_record python_install_record
# What: Install distribution-specific configuration.
# Why: Generic install does not own service integration.
mkdir -p $RPM_BUILD_ROOT%{_sysconfdir}/logrotate.d
install -m 644 packaging/RedHat/logrotate.d/distcc $RPM_BUILD_ROOT%{_sysconfdir}/logrotate.d/distcc
mkdir -p $RPM_BUILD_ROOT%{_sysconfdir}/xinetd.d
install -m 644 packaging/RedHat/xinetd.d/distcc $RPM_BUILD_ROOT%{_sysconfdir}/xinetd.d/distcc
mkdir -p $RPM_BUILD_ROOT%{_sysconfdir}/init.d
install -m 755 packaging/RedHat/init.d/distcc $RPM_BUILD_ROOT%{_sysconfdir}/init.d/distcc
# What: Install RPM compiler masquerade links.
# Why: They belong only to the client package.
mkdir -p $RPM_BUILD_ROOT/%{_libdir}/distcc
ln -s %{_bindir}/distcc $RPM_BUILD_ROOT/%{_libdir}/distcc/cc
ln -s %{_bindir}/distcc $RPM_BUILD_ROOT/%{_libdir}/distcc/c++
ln -s %{_bindir}/distcc $RPM_BUILD_ROOT/%{_libdir}/distcc/gcc
ln -s %{_bindir}/distcc $RPM_BUILD_ROOT/%{_libdir}/distcc/g++

%check
# What: Import the staged Pump extension.
# Why: The installed Python must load the native module.
grep -Fx "PYTHON=%{pump_python}" "%{buildroot}%{_bindir}/pump"
include_server="$(grep '/include_server\.py$' python_install_record)"
test -f "%{buildroot}${include_server}"
PYTHONPATH="%{buildroot}${include_server%/*}" "%{pump_python}" -B -S -c \
  'import distcc_pump_c_extensions'

%clean
rm -rf $RPM_BUILD_ROOT

%files -f python_install_record
%defattr(-, root, root, 0755)
%{_bindir}/distcc
%{_bindir}/distccmon-text
%{_bindir}/lsdistcc
%{_libdir}/distcc
%{_bindir}/pump
%{_sbindir}/update-distcc-symlinks
%dir %{_sysconfdir}/distcc
%config %{_sysconfdir}/distcc/hosts
%doc %{_mandir}/man1/distcc.1.gz
%doc %{_mandir}/man1/distccmon-text.1.gz
%doc %{_mandir}/man1/pump.1.gz
%doc %{_mandir}/man1/include_server.1.gz
%doc %{_mandir}/man1/lsdistcc.1.gz
%doc %{_docdir}


%package server
Summary: Server side program for distributed C/C++ compilations.
Group: Development/Languages
Provides: distccd
# What: Install the account tools before the server.
# Why: The pre-install script needs them.
Requires(pre): /usr/bin/getent
Requires(pre): /usr/sbin/useradd
# What: Replace the distribution's distcc server.
# Why: Fedora and RHEL ship overlapping server paths.
# From: #412 #437
Conflicts: distcc-server
Obsoletes: distcc-server
Obsoletes: crosstool-distcc-server

%description server
distcc is a program to distribute compilation of C or C++ code across several
machines on a network. distcc should always generate the same results as a
local compile, is simple to install and use, and is often two or more times
faster than a local compile.

%files server
%defattr(-, root, root, 0755)
%{_bindir}/distccd
%dir %{_sysconfdir}/logrotate.d
%config %{_sysconfdir}/logrotate.d/distcc
# What: Package the init script without its directory.
# Why: Red Hat's chkconfig owns the init.d symlink.
%config %{_sysconfdir}/init.d/distcc
%dir %{_sysconfdir}/xinetd.d/
%config %{_sysconfdir}/xinetd.d/distcc
%dir %{_sysconfdir}/distcc
%config %{_sysconfdir}/distcc/clients.allow
%config %{_sysconfdir}/distcc/commands.allow.sh
%dir %{_sysconfdir}/default
%config %{_sysconfdir}/default/distcc
%doc %{_mandir}/man1/distccd.1.gz

%pre server
# What: Create the Red Hat service account before unpacking.
# Why: RPM only aborts an installation from this stage.
DISTCC_USER=distcc
if [ -s /etc/redhat-release ] && ! getent passwd "$DISTCC_USER" > /dev/null; then
  if [ -r /etc/init.d/functions ] &&
     grep -F 'nice initlog $INITLOG_ARGS -c "su - $user' /etc/init.d/functions |
       grep -Fv '.-s ' > /dev/null; then
    # What: Keep a login shell but no home directory.
    # Why: Legacy Red Hat invokes the service via su -.
    # From: #284
    /usr/sbin/useradd -d /nonexistent -r $DISTCC_USER || exit 1
  else
    # What: Disable shell login for modern service users.
    # Why: These init scripts do not need a login shell.
    /usr/sbin/useradd -d /nonexistent -r -s /sbin/nologin $DISTCC_USER || exit 1
  fi
fi

%post server
DISTCC_USER=distcc
if [ -s /etc/redhat-release ]; then
  if %{has_legacy_sysv}; then
    /sbin/service distcc stop &>/dev/null || :
  fi
else
  echo Creating $DISTCC_USER user...
  if ! id $DISTCC_USER > /dev/null 2>&1 ; then
    if ! getent group "$DISTCC_USER" > /dev/null; then
      addgroup --system --gid 11 "$DISTCC_USER" || exit $?
    fi
    # What: Match Debian's service account home path.
    # Why: The daemon does not require a home directory.
    # From: #284
    adduser --quiet --system --gid 11 \
      --home /nonexistent --no-create-home --uid 15 "$DISTCC_USER" || exit $?
  fi
fi

DISTCC_LOGFILE=/var/log/distccd.log
if [ ! -s $DISTCC_LOGFILE ]; then
  touch $DISTCC_LOGFILE
  chown ${DISTCC_USER}:adm $DISTCC_LOGFILE
  chmod 640 $DISTCC_LOGFILE
fi

# What: Update the existing named-service registry.
# Why: Distccd can use its numeric port without it.
# From: PR #702
if [ -f /etc/services ] && ! grep -q "3632/tcp" /etc/services; then
  echo -e "distcc\t\t3632/tcp\t\t\t# Distcc Distributed Compiler" >> /etc/services
fi

# What: Update the existing TCP wrappers allowlist.
# Why: Systems without TCP wrappers need no file.
# From: PR #702
if [ -f /etc/hosts.allow ] && ! grep -q "^distcc:" /etc/hosts.allow; then
  echo -e "distcc:\t127.0.0.1" >> /etc/hosts.allow
fi

# What: Register and start the packaged service.
# Why: Automatic startup needs an installed backend.
# From: PR #702
if [ -s /etc/redhat-release ]; then
  if %{has_legacy_sysv}; then
    /sbin/chkconfig --add distcc && /etc/init.d/distcc start
  else
    printf '%s\n' 'No legacy distcc service manager is installed; configure distccd separately.'
  fi
else
  if [ -x "/etc/init.d/distcc" ]; then
    update-rc.d -f distcc remove >/dev/null
    update-rc.d distcc defaults 95 05 >/dev/null
    if [ -x /usr/sbin/invoke-rc.d ]; then
      start_command="invoke-rc.d distcc start"
    else
      start_command="/etc/init.d/distcc start"
    fi
    $start_command || {
        echo "To enable distcc's TCP mode, you should edit these files"
        echo "        %{_sysconfdir}/distcc/clients.allow"
        echo "        %{_sysconfdir}/distcc/commands.allow.sh"
        echo "and then run (as root)"
        echo "        $start_command"
        echo "For more info, including alternatives to TCP mode, see"
        echo "%{_docdir}/INSTALL and %{_docdir}/examples/README."
    }
  fi
fi

%preun server
# What: Remove the package's hosts.allow entry.
# Why: The removed service should not retain access.
if [ -f /etc/hosts.allow ] && grep -q "^distcc:" /etc/hosts.allow; then
  sed -e "/^distcc/d" /etc/hosts.allow > /etc/hosts.allow.new
  mv /etc/hosts.allow.new /etc/hosts.allow
fi

# What: Stop the service and clear runlevel settings.
# Why: Only final removal stops the Red Hat daemon.
if [ -s /etc/redhat-release ]; then
  if [ "$1" -eq 0 ] && %{has_legacy_sysv}; then
    /sbin/service distcc stop && /sbin/chkconfig --del distcc
  fi
else
  if [ -x "/etc/init.d/distcc" ]; then
    if [ -x /usr/sbin/invoke-rc.d ] ; then
      invoke-rc.d distcc stop || exit 0
    else
      /etc/init.d/distcc stop || exit 0
    fi
  fi
fi

%postun server
# What: Keep the distcc account after package removal.
# Why: Debian retains the account even after purge.
# From: #284
if [ -s /etc/debian_version ]; then
  case "$1" in
    purge)
      ;;
    remove)
      ;;
    upgrade|failed-upgrade|abort-install|abort-upgrade|disappear)
      ;;
    *)
      echo "postrm called with unknown argument \`$1'" >&2
      exit 1
    ;;
  esac

  if [ "$1" = "purge" ] ; then
    # What: Delete persistent Debian runlevel links.
    # Why: update-rc.d runs after init script removal.
    update-rc.d distcc remove >/dev/null || exit 0
  fi
fi


%changelog
* Sat Mar 12 2008 Craig Silverstein <opensource@google.com> 3.0-1
- Updated to 3.0
- Added include-server files
- useradd is run in post- rather than pre-install
- distcc server is automatically started
- Remove source package generation
- Man pages are now unzipped
- Deb packages now also built, using alien

* Sat May 31 2003 Terry Griffin <terryg@axian.com> 2.5-2
- Updated to 2.5

* Sat May 24 2003 Terry Griffin <terryg@axian.com> 2.4.2-2
- Updated to 2.4.2

* Sat May 17 2003 Terry Griffin <terryg@axian.com> 2.3-2
- Updated to 2.3

* Sun May 04 2003 Terry Griffin <terryg@axian.com> 2.1-2
- Updated to 2.1
- Added symbolic links for masquerade mode

* Fri Mar 28 2003 Terry Griffin <terryg@axian.com> 2.0.1-2
- Updated to 2.0.1
- Removed info file from document list.

* Tue Feb 25 2003 Terry Griffin <terryg@axian.com> 1.2.1-2
- Updated to 1.2.1

* Mon Jan 27 2003 Terry Griffin <terryg@axian.com> 1.1-2
- Updated to 1.1
- Minor improvements to the RPM spec file

* Mon Dec 16 2002 Terry Griffin <terryg@axian.com> 0.15-2
- Changed server user back to 'nobody'

* Fri Dec 13 2002 Terry Griffin <terryg@axian.com> 0.15-2
- Updated to 0.15
- Changed port number in server configs to 3632

* Sat Nov 23 2002 Terry Griffin <terryg@axian.com> 0.14-2
- Updated to 0.14
- Major rework of the RPM spec file
- Added Red Hat server config files for both xinetd and SysV init.
- Change server user to daemon.

* Sat Nov 09 2002 Terry Griffin <terryg@axian.com> 0.12-1
- Updated to 0.12

* Thu Oct 10 2002 Terry Griffin <terryg@axian.com> 0.11-3
- First binary packages for Red Hat 8.x
- Fixed xinetd config file for location of distccd.

* Mon Sep 30 2002 Terry Griffin <terryg@axian.com> 0.11-2
- Moved distccd back to /usr/bin from /usr/sbin.

* Sat Sep 28 2002 Terry Griffin <terryg@axian.com> 0.11-1
- Initial build (Red Hat 7.x)
- Client and server in separate binary packages
- Added xinetd config file
- Moved distccd to /usr/sbin
- Added version number suffix to the documentation directory
