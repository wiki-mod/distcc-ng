#!/bin/sh -e

# What: Convert RPM builds to Debian packages.
# Why: Relative paths assume the packaging directory.

PACKAGE="$1";
VERSION="$2";
shift; shift;

# What: Remove previous Debian package files.
# Why: RPM conversion changes the version spelling.
# From: #412 #437
rm -f *.deb

for file in "$@"; do
  fakeroot alien -c -k -v "$file"
done

# What: Add a runtime dependency to Debian metadata.
# Why: Alien omits dependencies used by scriptlets.
# From: PR #702
add_dependency()
{
  if grep -q '^Depends:' "$1"; then
    sed -i "s/^Depends:[[:blank:]]*/Depends: ${2}, /" "$1"
  else
    printf 'Depends: %s\n' "$2" >> "$1"
  fi
}

# What: Declare Debian Conflicts and Replaces.
# Why: Every split package overlaps Debian's distcc.
# From: #412 #437
for deb in *.deb; do
  work_dir="$(mktemp -d)"
  fakeroot dpkg-deb -R "$deb" "$work_dir"
  if ! grep -q '^Conflicts:' "$work_dir/DEBIAN/control"; then
    printf 'Conflicts: distcc\n' >> "$work_dir/DEBIAN/control"
  fi
  if ! grep -q '^Replaces:' "$work_dir/DEBIAN/control"; then
    printf 'Replaces: distcc\n' >> "$work_dir/DEBIAN/control"
  fi

  # What: Use Debian's distcc-pump command name.
  # Why: A generic pump command would pollute PATH.
  # From: #485 #486
  if [ -f "$work_dir/usr/bin/pump" ]; then
    # What: Declare the client Pump interpreter dependency.
    # Why: Alien does not carry over RPM file dependencies.
    : "${DISTCC_PACKAGE_PYTHON_VERSION:?Configure packaging with Python first}"
    add_dependency "$work_dir/DEBIAN/control" "python${DISTCC_PACKAGE_PYTHON_VERSION}"
    mv "$work_dir/usr/bin/pump" "$work_dir/usr/bin/distcc-pump"
  fi
  # What: Declare the Debian server account tools.
  # Why: The daemon scriptlets invoke adduser.
  # From: PR #702
  if [ -f "$work_dir/usr/bin/distccd" ]; then
    add_dependency "$work_dir/DEBIAN/control" adduser
  fi
  if [ -f "$work_dir/usr/share/man/man1/pump.1.gz" ]; then
    mv "$work_dir/usr/share/man/man1/pump.1.gz" \
       "$work_dir/usr/share/man/man1/distcc-pump.1.gz"
  fi

  # What: Recompute package file checksums.
  # Why: dpkg-deb retains the old paths after renames.
  # From: #485 #486
  if [ -f "$work_dir/DEBIAN/md5sums" ]; then
    ( cd "$work_dir" && \
      find . -type f ! -path './DEBIAN/*' -exec md5sum {} \; \
        | sed 's|^\./||' > DEBIAN/md5sums )
  fi

  fakeroot dpkg-deb -b "$work_dir" "$deb"
  rm -rf "$work_dir"
done

echo
echo "The Debian package files are located in $PWD:"
ls *.deb
