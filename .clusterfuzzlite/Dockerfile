# ClusterFuzzLite build environment for distcc-ng (refs #267, Scorecard's
# FuzzingID -- OSS-Fuzz itself was evaluated and rejected as not realistic
# for a young fork without "a significant user base and/or critical to
# the global IT infrastructure", OSS-Fuzz's own stated acceptance bar;
# ClusterFuzzLite is the self-hosted alternative with no such gate).
#
# base-builder's default "v1" tag is Ubuntu 20.04-based, which only ships
# autoconf 2.69 via apt (confirmed live: "configure.ac:12: error: Autoconf
# version 2.71 or higher is required"). Tried switching to the newer
# "ubuntu-24-04" tag instead (a real, published tag, verified via GCR's
# tags/list API) to get autoconf 2.71 via apt directly -- but that
# introduced a WORSE, harder-to-diagnose problem: ClusterFuzzLite's
# post-build "bad build check" runs the built binary directly on the
# GitHub Actions HOST runner (not inside this build container) -- so a
# binary linked against Ubuntu 24.04's newer glibc (2.38) fails there
# with "version `GLIBC_2.38' not found", since the host runner's own
# glibc is older. Ubuntu 20.04's glibc is old enough to be compatible
# with that host runner (this is exactly why ClusterFuzzLite's own
# documented examples default to :v1, not a newer tag) -- so :v1 stays,
# and autoconf 2.71 is built from source instead (small, no compile-heavy
# dependency; sha256 verified against the actual downloaded tarball, not
# copied from an unverified third-party listing).
#
# Was left unpinned unlike this repo's other Dockerfiles
# (docker/release/Dockerfile, docker/verify/Dockerfile), matching
# ClusterFuzzLite's own documented convention: OSS-Fuzz actively maintains
# this image as its own build environment (clang, libFuzzer, sanitizer
# runtimes), and pinning it to a point-in-time digest would mean missing
# exactly the clang/sanitizer updates this image exists to track.
#
# Superseded (maintainer decision, 2026-07-30, issue #267): now pinned to a
# fixed digest to close Scorecard's PinnedDependenciesID finding. This
# weakens the "always track OSS-Fuzz's latest clang/sanitizer build" intent
# to "refreshed whenever Dependabot's weekly docker-ecosystem scan
# (.github/dependabot.yml, now covering this directory too) bumps the
# pinned digest" -- accepted tradeoff, not an oversight.
FROM gcr.io/oss-fuzz-base/base-builder@sha256:036f688603a7b11d4128d130af99beb83f492b791ff874d8567982e6e6b01601

RUN apt-get update && apt-get install -y --no-install-recommends \
      automake \
      libtool \
      pkg-config \
      libpopt-dev \
      libavahi-client-dev \
      libzstd-dev \
      libelf-dev \
      libseccomp-dev \
      python3-dev \
      python3-setuptools \
      # src/auth.h unconditionally includes <gssapi/gssapi.h> -- confirmed
      # live (build failure: "fatal error: 'gssapi/gssapi.h' file not
      # found"). libkrb5-dev provides it, same package docker/verify/Dockerfile
      # already installs for its Samba-sized dependency surface.
      libkrb5-dev && \
    rm -rf /var/lib/apt/lists/*

# Docker's default RUN shell is /bin/sh (dash on this image), which
# doesn't support `set -o pipefail` -- confirmed live: "set: Illegal
# option -o pipefail". bash is needed for the autoconf build step below.
SHELL ["/bin/bash", "-c"]

# autoconf 2.71+ built from source -- :v1's Ubuntu 20.04 base only ships
# 2.69 via apt, but configure.ac requires AC_PREREQ([2.71]). sha256
# computed directly from the real downloaded tarball, not copied from an
# unverified third-party listing.
RUN set -euo pipefail; \
    curl -fsSL https://ftp.gnu.org/gnu/autoconf/autoconf-2.71.tar.gz -o /tmp/autoconf-2.71.tar.gz; \
    echo "431075ad0bf529ef13cb41e9042c542381103e80015686222b8a9d4abef42a1c  /tmp/autoconf-2.71.tar.gz" | sha256sum -c -; \
    tar -xzf /tmp/autoconf-2.71.tar.gz -C /tmp; \
    ( cd /tmp/autoconf-2.71 && ./configure && make -j"$(nproc)" && make install ); \
    rm -rf /tmp/autoconf-2.71 /tmp/autoconf-2.71.tar.gz; \
    autoconf --version | head -1

COPY . $SRC/distcc-ng
COPY ./.clusterfuzzlite/build.sh $SRC/
WORKDIR $SRC/distcc-ng
