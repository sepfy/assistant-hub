#!/usr/bin/env bash
# Linux x86-64. All downloaded dependencies are local to the build tree.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .deps/native
cd .deps
get() {
  if [[ ! -s "$2" ]]; then
    curl -fsSL --retry 2 "$1" -o "$2.part"
    mv "$2.part" "$2"
  fi
  echo "$3  $2" | sha256sum -c -
}
get https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/v2.0.4/sherpa-onnx/c-api/c-api.h c-api.h 584fab7e0a2e5efc2655fcf181f5949bf2fb506fbec0994c042cdf57b3ed277b
get https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.20.1/httplib.h httplib.h 7d3f813d05dad23b9c66eb6d9c1ff3d66f6acfaf6e5900ce960f7990e78079ea
if [[ ! -f native/libsherpa-onnx-c-api.so ]]; then
  curl -fsSL https://registry.npmjs.org/sherpa-onnx-linux-x64/-/sherpa-onnx-linux-x64-2.0.4.tgz |
    tar xz -C native --strip-components=1 package/libonnxruntime.so package/libsherpa-onnx-c-api.so
fi
sha256sum -c - <<'SUM'
4b3607aebd1784b26b6f9b20e4bd974c7ab8287043e4d095cb7d2cb40b5e566e  native/libonnxruntime.so
a90f21e18a473b0d026f8ad4ec8b01f1c4b4e78bb7f6e72aecc34b23f80de448  native/libsherpa-onnx-c-api.so
SUM
if [[ ! -e sys/usr/include/nlohmann/json.hpp ]]; then
  apt-get download libssl-dev libcurl4-openssl-dev libopus-dev nlohmann-json3-dev
  for f in *.deb; do dpkg-deb -x "$f" sys; done
fi
if [[ ! -e out/libdatachannel.so ]]; then
  get https://github.com/paullouisageneau/libdatachannel/releases/download/v0.25.0/libdatachannel-v0.25.0.zip rtc.zip 237bef682765b9cdc455b705618e2bae9468bb68673ce5c4b1c510dad978beff
  unzip -oq rtc.zip
  export CPLUS_INCLUDE_PATH="$PWD/sys/usr/include:$PWD/sys/usr/include/x86_64-linux-gnu"
  export C_INCLUDE_PATH="$CPLUS_INCLUDE_PATH"
  cmake -S . -B out -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
    -DNO_EXAMPLES=ON -DNO_TESTS=ON -DNO_WEBSOCKET=ON -DOPENSSL_INCLUDE_DIR="$PWD/sys/usr/include" \
    -DOPENSSL_CRYPTO_LIBRARY=/usr/lib/x86_64-linux-gnu/libcrypto.so.3 -DOPENSSL_SSL_LIBRARY=/usr/lib/x86_64-linux-gnu/libssl.so.3
  cmake --build out -j4
fi
cd ..
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG"
cmake --build build -j4
