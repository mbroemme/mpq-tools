#!/bin/sh
set -eu
umask 022
export LC_ALL=C
test "$(id -u)" -ne 0
id
cat revisions
uname -a
df -P .
export HOME="$PWD"
mk=gmake
case $(uname -s) in
    FreeBSD) CC=clang; freebsd-version; df -T . ;;
    OpenBSD) CC=clang; export CPPFLAGS=-I/usr/local/include LDFLAGS=-L/usr/local/lib ;;
    NetBSD) CC=cc; export PATH="/usr/pkg/bin:$PATH" ;;
    SunOS)
        export PATH="/usr/gnu/bin:/usr/xpg4/bin:$PATH"
        CC=gcc
        cat /etc/release
        grep -F 'Oracle Solaris 11.4' /etc/release
        test "$(isainfo -b)" = 64
        test "$(gcc -dumpversion | cut -d. -f1)" = 14
        /usr/bin/df -n .
        ;;
    Darwin) mk="make"; sw_vers; echo "$SDKROOT" ;;
    Linux) CC=gcc; mk="make"; getconf GNU_LIBC_VERSION; df -T . ;;
esac
export CC MAKE="$mk"
"$CC" --version
"$mk" --version
py=$(command -v python3 || true)
if test -z "$py"; then
    for exe in /usr/pkg/bin/python3.?? /usr/local/bin/python3.?? /usr/bin/python3.??; do
        if test -x "$exe"; then py=$exe; break; fi
    done
fi
test -n "$py"
gzip -dc portable/fixtures.tar.gz > fixtures.tar
tar xf fixtures.tar
"$py" - "${1:-native}" <<'PY'
from hashlib import sha256
from pathlib import Path
import platform, struct, sys
if not __debug__:
    raise SystemExit("Assertions required")
print(sys.version, platform.machine(), sys.byteorder, struct.calcsize('P') * 8)
assert struct.calcsize('P') == 8
if sys.argv[1] == "s390x":
    assert platform.machine() == "s390x"
    assert sys.byteorder == "big"
for manifest in ["sources.sha256", "portable/fixtures.sha256"]:
    for line in Path(manifest).read_text().splitlines():
        digest, name = line.split('  ')
        assert sha256(Path(name).read_bytes()).hexdigest() == digest, name
        if name.startswith('fixtures/'):
            print(digest, name)
    print("Verified", manifest)
PY

prefix=$PWD/sdk
echo "Building libmpq"
(
    cd library
    ./configure --disable-static --prefix="$prefix" || { tail -100 config.log; exit 1; }
    "$mk" -j2 V=1
    "$mk" install
)
echo "Building mpq-tools"
export LIBMPQ_CFLAGS="-I$prefix/include" LIBMPQ_LIBS="-L$prefix/lib -lmpq"
export LD_LIBRARY_PATH="$prefix/lib"
./configure CFLAGS="-O2 -std=c99 -Wall -Wextra -Wpedantic -Werror" ||
    { tail -100 config.log; exit 1; }
"$mk" -j2 V=1
file src/mpq "$prefix"/lib/libmpq.*
if [ "${1:-native}" = s390x ]; then
    file src/mpq | grep 'ELF 64-bit MSB.*S/390'
    file "$prefix"/lib/libmpq.so.* | grep 'ELF 64-bit MSB.*S/390'
fi
if test "$(uname -s)" = Darwin; then
    otool -L src/mpq
    DYLD_PRINT_LIBRARIES=1 src/mpq --version >version.log 2>loaded.log ||
        { cat loaded.log; exit 1; }
else
    ldd src/mpq >loaded.log 2>&1 || { cat loaded.log; exit 1; }
    src/mpq --version >version.log
fi
cat loaded.log version.log
grep -F "$prefix/lib/libmpq" loaded.log
grep -F '(libmpq 0.9.0)' version.log
echo "PASS build and private library"

src/mpq info fixtures/matrix1 >info.log || { cat info.log; exit 1; }
cat info.log
src/mpq list fixtures/matrix1 >list.log || { cat list.log; exit 1; }
cat list.log
grep -Fx 'Format: MPQ v1, offset 0 bytes, 7 members' info.log
grep -Fx 'Format: MPQ v1' list.log
grep -Fx 'Members: 7' list.log
grep -Fx 'Summary: 7 members listed, 6 names resolved' list.log
for log in info.log list.log; do
    grep -Fx 'Storage: 1117338 packed bytes, 1245241 unpacked bytes, 10.27% savings' "$log"
done
echo "PASS metadata"
"$py" -u portable/check.py src/mpq cli
