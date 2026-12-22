#!/bin/sh
set -eu
rev=$(git rev-parse HEAD)
test "$rev" = "$GITHUB_SHA"
dep=$(git -C library rev-parse HEAD)
test "$dep" = 2ff8f71f8c193dfeea8b414f3e787696ca6d855b
printf 'mpq-tools %s\nlibmpq %s\n' "$rev" "$dep" | tee revisions
python3 - <<'PY'
from hashlib import sha256
from pathlib import Path
with open("sources.sha256", "w") as out:
    for root in (Path("."), Path("library")):
        for name in ("configure.ac", "Makefile.am", "src/Makefile.am",
                     "src/*.c", "src/*.h", "include/**/*.h"):
            for path in sorted(root.glob(name)):
                digest = sha256(path.read_bytes()).hexdigest()
                print(digest, path, sep="  ", file=out)
                if path == Path("src/mpq-filesystem.c"):
                    print(digest, path)
                    if digest != "51de0c4ad76914a58eefb30ff2e4a88a9bfc40b493b58737d8768b95b916348b":
                        raise SystemExit("Unexpected filesystem source")
PY
(cd library && sh -e autogen.sh)
sh -e autogen.sh
if [ "$(uname -s)" = Linux ]; then
    tar --exclude=.git --exclude=autom4te.cache -cf "$RUNNER_TEMP/inputs.tar" .
    mv "$RUNNER_TEMP/inputs.tar" .
fi
