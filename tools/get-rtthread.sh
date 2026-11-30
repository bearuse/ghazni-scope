#!/bin/sh
# RT-Thread's kernel for examples/rtthread-mps2: only the parts it builds
# (src, include, the Cortex-M3 port) of a fixed release, into
# third_party/rt-thread (not part of this repository: RT-Thread's own
# repository is large, mostly board support). Apache-2.0.
set -e
TAG=${RTTHREAD_TAG:-v5.3.0}
DIR=$(cd "$(dirname "$0")/.." && pwd)/third_party/rt-thread
if [ -f "$DIR/include/rtthread.h" ]; then
    echo "RT-Thread is in $DIR already"; exit 0
fi
git clone -q --depth 1 --branch "$TAG" --filter=blob:none --sparse https://github.com/RT-Thread/rt-thread "$DIR"
git -C "$DIR" sparse-checkout set src include libcpu/arm/cortex-m3 libcpu/arm/common
echo "RT-Thread $TAG in $DIR"
