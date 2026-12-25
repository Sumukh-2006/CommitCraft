"""Write real files for the fuzzer to start from: python3 tests/seeds.py <directory>"""

import os, subprocess, sys, tempfile, zlib

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
d = tempfile.mkdtemp()
n = 0
env = {
    **os.environ,
    "GIT_AUTHOR_NAME": "a",
    "GIT_AUTHOR_EMAIL": "a@b",
    "GIT_COMMITTER_NAME": "a",
    "GIT_COMMITTER_EMAIL": "a@b",
}


def git(*a, inp=None):
    return subprocess.run(["git", *a], cwd=d, input=inp, capture_output=True, env=env, check=True).stdout


def put(kind, data):
    global n
    n += 1
    open(f"{out}/{kind}-{n}", "wb").write(bytes([kind]) + data)


git("init", "-q")
for i in range(6):
    os.makedirs(f"{d}/s{i % 2}", exist_ok=True)
    open(f"{d}/s{i % 2}/f{i}", "w").write("".join(f"line {j * (i + 1) % 17}\n" for j in range(30)))
    open(f"{d}/x", "a").write(f"more {i}\n" * 5)
    git("add", "-A")
    git("commit", "-qm", f"c{i}\n\nbody")
index = open(d + "/.git/index", "rb").read()
put(5, index)
names = git("rev-list", "--objects", "--all").split(b"\n")
oids = [l.split()[0].decode() for l in names if l]
for o in oids[:12]:
    raw = open(f"{d}/.git/objects/{o[:2]}/{o[2:]}", "rb").read()
    put(0, raw)
    put(1, zlib.decompress(raw))
for r in ("HEAD", "HEAD~2"):
    put(4, git("cat-file", "commit", r))
    put(3, git("cat-file", "tree", r + "^{tree}"))
for args in ([], ["--delta-base-offset"]):
    put(6, git("pack-objects", "--stdout", "-q", *args, inp="\n".join(oids).encode()))
a, b = git("show", "HEAD~3:x"), git("show", "HEAD:x")
put(
    2,
    a
    + b"\xff"
    + bytes([len(a) & 127 | 128, len(a) >> 7, 40])
    + b"\x90\x10"
    + b"\x05hello"
    + b"\xb1\x02\x20\x01",
)
for k in (7, 8):
    put(k, a + b"\xff" + b)
    put(k, b"a\nb\nc\nb\n\xffb\nc\na\nb\nb\n")
    put(k, git("show", "HEAD:s0/f0") + b"\xff" + git("show", "HEAD:s1/f1"))
