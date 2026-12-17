# Linux test environment for cc89: builds and runs the compiler against gcc.
# The repo is bind-mounted at /work (see tt.ps1 / the git hooks), so source edits
# are live and all build/test artifacts land back on the host filesystem.
#
#   docker build -t cc89-test .
#   docker run --rm -v "<repo>:/work" cc89-test bash -lc "python3 tools/tt.py run 9"
#
# The default command is a shell so the image doubles as an interactive dev
# container; the test-runner entry points above are the usual things to run.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends \
        g++ cmake make gcc libc6-dev python3 ca-certificates \
        valgrind \
        gcc-aarch64-linux-gnu libc6-dev-arm64-cross qemu-user \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /work
# clang-format is intentionally absent: CMakeLists gates its format target on
# find_program(), so without the binary the container build never reformats the
# host src/ tree.
CMD ["bash"]
