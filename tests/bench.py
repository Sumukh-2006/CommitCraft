"""Time craft and git doing the same work: python3 tests/bench.py <bare repository>   (medians)

Check first that `git` is built for this processor: a translated Git makes craft look far better than it is."""

import os, platform, statistics, subprocess, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from server import serve

craft = os.path.abspath("build/craft")
src = os.path.abspath(sys.argv[1])
d = tempfile.mkdtemp()
s = serve(os.path.dirname(src))
url = f"{s.url}/{os.path.basename(src)}"
built = subprocess.run(["git", "version", "--build-options"], capture_output=True, text=True).stdout
if platform.machine().replace("aarch64", "arm64") not in built.replace("aarch64", "arm64"):
    sys.exit("this git was built for another processor, so the comparison would be unfair")
print(built.split("\n")[0])
env = {
    **os.environ,
    "GIT_AUTHOR_NAME": "a",
    "GIT_AUTHOR_EMAIL": "a@b",
    "GIT_COMMITTER_NAME": "a",
    "GIT_COMMITTER_EMAIL": "a@b",
}


def run(cwd, *a):
    t = time.perf_counter()
    r = subprocess.run(a, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env=env)
    t = time.perf_counter() - t
    if r.returncode:
        sys.exit(f"{a}: {r.stderr.decode()}")
    return t


def show(what, g, c):
    print(f"{what:38} git {statistics.median(g):7.3f} s   craft {statistics.median(c):7.3f} s", flush=True)


g, c = [], []
for i in range(3):
    g.append(run(d, "git", "clone", "-q", url, f"g{i}"))
    c.append(run(d, craft, "clone", url, f"c{i}"))
show("clone (local server)", g, c)
G, C = d + "/g0", d + "/c0"
for what, a, b, n in [
    ("status, nothing changed", ["git", "status"], [craft, "status"], 15),
    ("log --oneline, whole history", ["git", "log", "--oneline"], [craft, "log", "--oneline"], 9),
    (
        "merge-base of two releases",
        ["git", "merge-base", "5.0.0", "7.0.0"],
        [craft, "merge-base", "5.0.0", "7.0.0"],
        9,
    ),
    (
        "diff of two releases",
        ["git", "diff", "--no-renames", "6.0.0", "7.0.0"],
        [craft, "diff", "6.0.0", "7.0.0"],
        7,
    ),
]:
    show(what, [run(G, *a) for _ in range(n)], [run(C, *b) for _ in range(n)])
g, c = [], []
for i in range(3):
    for w in (G, C):
        os.makedirs(f"{w}/many{i}")
        for k in range(5000):
            open(f"{w}/many{i}/{k}", "w").write(f"{i} {k}\n" * 20)
    g.append(run(G, "git", "-c", "core.fsync=loose-object,index,reference", "add", "-A"))
    c.append(run(C, craft, "add", "-A"))
    run(G, "git", "commit", "-qm", "x")
    run(C, craft, "commit", "-m", "x")
show("add 5,000 new files, synced to disk", g, c)
size = lambda w: (
    sum(
        os.path.getsize(os.path.join(p, f))
        for p, _, fs in os.walk(w + "/.git/objects/pack")
        for f in fs
        if f.endswith(".pack")
    )
    / 1e6
)
# craft always looks for new deltas; `git gc` normally keeps the ones it downloaded, so ask Git to do the same work.
show(
    "pack everything again",
    [run(G, "git", "repack", "-a", "-d", "-F", "-q") for _ in range(3)],
    [run(C, craft, "gc") for _ in range(3)],
)
print(f"{'size of that pack':38} git {size(G):7.1f} MB  craft {size(C):7.1f} MB")
print(
    "git fsck of craft's repository:",
    "clean"
    if not subprocess.run(["git", "fsck", "--full"], cwd=C, capture_output=True).returncode
    else "PROBLEMS",
)
print(d)
