# Image for https://github.com/anthropics/oss-scanner.
# The scanner builds this file with the repository as the context,
# then audits /src with no network.  Everything a later rebuild or
# test run needs is installed here.
#
# The packages are those of the build-clang job in
# .github/workflows/build.yml, plus:
#   valgrind  configure finds it, and make check then runs every test
#             under it
#   dnsutils  DnsSeed runs `dig`
#   gdb       for reproducers

FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        autoconf \
        autoconf-archive \
        automake \
        build-essential \
        ca-certificates \
        clang \
        curl \
        dnsutils \
        gdb \
        git \
        libcurl4-openssl-dev \
        libev-dev \
        libsqlite3-dev \
        libtool \
        libunwind-dev \
        pkg-config \
        valgrind \
    && rm -rf /var/lib/apt/lists/*

# scanner contract: the checkout lives at /src
COPY . /src
WORKDIR /src

# The build writes commit_hash.h from git.  A checkout without .git
# and without that file (a release tarball has it) gets a placeholder,
# so the build does not stop.
RUN if ! git rev-parse --is-inside-work-tree > /dev/null 2>&1 \
       && [ ! -f commit_hash.h ]; then \
        printf '#pragma once\n#define GIT_COMMIT_HASH "%s"\n#define GIT_DESCRIBE "%s"\n' \
            unknown unknown > commit_hash.h; \
    fi

# Default configuration, built in the tree as CI does.  -Og -g keeps
# the valgrind and gdb output readable.
RUN autoreconf -fi \
    && ./configure CFLAGS='-Og -g' CXXFLAGS='-Og -g' \
    && make -j"$(nproc)"

# Build the tests and show that the suite runs.  A failing or
# timed-out test must not discard the image.
RUN timeout 3600 make -j"$(nproc)" check-TESTS \
    || echo "WARNING: make check-TESTS reported failures"
