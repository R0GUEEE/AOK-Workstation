#!/bin/sh
# fakefsify_xattrs.sh -- a file's extended attributes, capabilities and ACLs
# through an export of a root and an import of it again.
#     FAKEFSIFY=.../fakefsify tests/manual/fakefsify_xattrs.sh [root]   (needs gcc)
#
# They were dropped by both, so a Fedora root's newuidmap could map no ids, and
# a root carried from one device to another lost its ACLs.
set -e
REPO=$(cd "$(dirname "$0")/../.." && pwd)
ISH=${ISH:-$REPO/build/ish}
FAKEFSIFY=${FAKEFSIFY:-$REPO/build/tools/fakefsify}
ROOT=${1:-$REPO/build/alpine-arm64-test}
WORK=$(mktemp -d "${TMPDIR:-/tmp}/aok-fx.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/in" "$WORK/small"
cat > "$WORK/in/x.c" <<'END'
#include <stdio.h>
#include <string.h>
#include <sys/xattr.h>
static const struct { const char *path, *name; char value[44]; int size; } all[] = {
    {"/realmnt-x/plain", "user.note", "a\0b", 3},
    {"/realmnt-x/plain", "trusted.t", "", 0},
    {"/realmnt-x/plain", "security.capability", "\1\0\0\2\0\40\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 20},
    {"/realmnt-x/acl", "system.posix_acl_access",
     "\2\0\0\0" "\1\0\6\0\377\377\377\377" "\2\0\4\0\7\0\0\0" "\4\0\4\0\377\377\377\377"
     "\20\0\4\0\377\377\377\377" "\40\0\0\0\377\377\377\377", 44},
    {"/realmnt-x/dir", "system.posix_acl_default",
     "\2\0\0\0" "\1\0\7\0\377\377\377\377" "\4\0\5\0\377\377\377\377"
     "\10\0\7\0\10\0\0\0" "\20\0\7\0\377\377\377\377" "\40\0\5\0\377\377\377\377", 44},
};
int main(int argc, char **argv) {
    int bad = 0;
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) {
        char path[64], got[100];
        snprintf(path, sizeof path, "%s%s", argv[2], strrchr(all[i].path, '/'));
        if (argv[1][0] == 's') {
            if (setxattr(path, all[i].name, all[i].value, all[i].size, 0)) { perror(all[i].name); bad++; }
            continue;
        }
        long n = getxattr(path, all[i].name, got, sizeof got);
        int ok = n == all[i].size && memcmp(got, all[i].value, n) == 0;
        printf("%s %s %s (%ld bytes)\n", ok ? "OK" : "FAIL", path, all[i].name, n);
        bad += !ok;
    }
    return bad != 0;
}
END
# A small root of its own, made from ROOT's busybox and loader.
guest() { ISH_REAL_MNT=$WORK/in "$ISH" -f "$1" /bin/sh -c "$2" < /dev/null; }
guest "$ROOT" 'gcc -O1 -static -o /realmnt/x /realmnt/x.c && cp /bin/busybox /realmnt/ && cp /lib/ld-musl-* /realmnt/'
mkdir -p "$WORK/small/bin" "$WORK/small/lib" "$WORK/small/realmnt"
cp "$WORK/in/busybox" "$WORK/small/bin/busybox"; cp "$WORK/in/busybox" "$WORK/small/bin/sh"
cp "$WORK"/in/ld-musl-* "$WORK/small/lib/"
(cd "$WORK/small" && COPYFILE_DISABLE=1 tar czf "$WORK/small.tar.gz" .)
"$FAKEFSIFY" "$WORK/small.tar.gz" "$WORK/one"
guest "$WORK/one" 'cd /; /bin/busybox mkdir -p d/dir; echo x > d/plain; echo y > d/acl; /realmnt/x set /d && /realmnt/x get /d'
ln -s "$FAKEFSIFY" "$WORK/unfakefsify"
"$WORK/unfakefsify" "$WORK/one" "$WORK/two.tar.gz"
"$FAKEFSIFY" "$WORK/two.tar.gz" "$WORK/two"
echo "-- after an export and an import"
guest "$WORK/two" '/realmnt/x get /d' || { echo FAIL; exit 1; }
echo "PASS: attributes, capabilities and ACLs come through"
