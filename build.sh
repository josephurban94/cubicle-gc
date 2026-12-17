#!/bin/sh
# Builds with the libogc2 Docker image, so no toolchain need be installed.
# Arguments go to make, for example: ./build.sh clean all
set -eu
cd "$(dirname "$0")"
exec docker run --rm -v "$PWD":/src -w /src ghcr.io/extremscorner/libogc2:latest make "$@"
