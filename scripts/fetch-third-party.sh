#!/bin/bash
# Downloads folly, glog, double-conversion, fmt and fast_float at the versions React
# Native pins, and lays them out the way RN's Gradle build does - which is what lets us
# use RN's own CMakeLists for each of them instead of writing five build files.
#
# The versions are read from React Native itself, so bumping RN bumps these.
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
rn="${RN_DIR:-$here/node_modules/react-native}"
tp="$rn/ReactAndroid/src/main/jni/third-party"
out="$here/third-party"
src="$out/src"

[ -d "$rn/ReactCommon" ] || { echo "No React Native at $rn - run npm install"; exit 1; }

version() { grep -E "^$1\s*=" "$rn/gradle/libs.versions.toml" | head -1 | sed 's/.*"\(.*\)".*/\1/'; }

folly_version=$(version folly)
glog_version=$(version glog)
dc_version=$(version doubleconversion)
fmt_version=$(version fmt)
ff_version=$(version fastFloat)
echo "folly $folly_version, glog $glog_version, double-conversion $dc_version, fmt $fmt_version, fast_float $ff_version"

mkdir -p "$out" "$src"
fetch() { # url file
    [ -f "$out/$2" ] || curl -sSL -o "$out/$2" "$1"
}
fetch "https://github.com/facebook/folly/archive/refs/tags/v$folly_version.tar.gz" folly.tgz
fetch "https://github.com/google/glog/archive/refs/tags/v$glog_version.tar.gz" glog.tgz
fetch "https://github.com/google/double-conversion/archive/refs/tags/v$dc_version.tar.gz" double-conversion.tgz
fetch "https://github.com/fmtlib/fmt/archive/refs/tags/$fmt_version.tar.gz" fmt.tgz
fetch "https://github.com/fastfloat/fast_float/archive/refs/tags/v$ff_version.tar.gz" fast_float.tgz

rm -rf "$src"; mkdir -p "$src"

# folly: sources at the root, RN's CMakeLists beside them
tar xzf "$out/folly.tgz" -C "$src" && mv "$src/folly-$folly_version" "$src/folly"
cp "$tp/folly/CMakeLists.txt" "$src/folly/"

# glog: RN ships the generated config.h but generates the public headers in a Gradle task
# that is not part of the npm package, so the substitution is repeated here.
mkdir -p "$src/glog"; tar xzf "$out/glog.tgz" -C "$src/glog"
cp "$tp/glog/CMakeLists.txt" "$tp/glog/config.h" "$src/glog/"
mkdir -p "$src/glog/exported/glog"
for template in "$src/glog/glog-$glog_version/src/glog/"*.h.in; do
    sed -e 's/@ac_cv_have_unistd_h@/1/g' -e 's/@ac_cv_have_stdint_h@/1/g' \
        -e 's/@ac_cv_have_systypes_h@/1/g' -e 's/@ac_cv_have_inttypes_h@/1/g' \
        -e 's/@ac_cv_have_libgflags@/0/g' -e 's/@ac_cv_have_uint16_t@/1/g' \
        -e 's/@ac_cv_have_u_int16_t@/0/g' -e 's/@ac_cv_have___uint16@/0/g' \
        -e 's/@ac_cv_have___builtin_expect@/1/g' -e 's/@ac_cv_have_libgflags_h@/0/g' \
        -e 's/@ac_cv_cxx_using_operator@/1/g' \
        -e 's/@ac_google_start_namespace@/namespace google {/g' \
        -e 's/@ac_google_end_namespace@/}/g' -e 's/@ac_google_namespace@/google/g' \
        -e 's/@ac_cv___attribute___noinline@/__attribute__((noinline))/g' \
        -e 's/@ac_cv___attribute___noreturn@/__attribute__((noreturn))/g' \
        -e 's/@ac_cv___attribute___printf_4_5@/__attribute__((__format__(__printf__, 4, 5)))/g' \
        "$template" > "$src/glog/exported/glog/$(basename "$template" .in)"
done
cp "$src/glog/glog-$glog_version/src/glog/log_severity.h" "$src/glog/exported/glog/"

# double-conversion: RN's recipe expects src/ renamed to double-conversion/
mkdir -p "$src/dc-tmp"; tar xzf "$out/double-conversion.tgz" -C "$src/dc-tmp"
mkdir -p "$src/double-conversion"
cp -r "$src/dc-tmp/double-conversion-$dc_version/src" "$src/double-conversion/double-conversion"
rm -rf "$src/dc-tmp"
cp "$tp/double-conversion/CMakeLists.txt" "$src/double-conversion/"

tar xzf "$out/fmt.tgz" -C "$src" && mv "$src/fmt-$fmt_version" "$src/fmt"
cp "$tp/fmt/CMakeLists.txt" "$src/fmt/"

tar xzf "$out/fast_float.tgz" -C "$src" && mv "$src/fast_float-$ff_version" "$src/fast_float"
cp "$tp/fast_float/CMakeLists.txt" "$src/fast_float/"

# RN compiles with -Werror, calibrated for clang. Every module includes this file itself,
# so overriding the function from a parent scope does not stick.
flags="$rn/ReactCommon/cmake-utils/react-native-flags.cmake"
if grep -q '^\s*-Werror$' "$flags"; then
    sed -i '/^\s*-Werror$/d' "$flags"
    echo "patched out -Werror in $flags"
fi

echo "third-party sources ready in $src"
