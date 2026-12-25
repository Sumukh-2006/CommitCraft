"""Stop craft at every write it makes, feed it damaged and hostile repositories, and check nothing is lost."""

import hashlib, os, shutil, struct, zlib
from lib import *


def tree_of(d):
    return {
        os.path.relpath(os.path.join(p, f), d): (
            os.readlink(os.path.join(p, f)) if os.path.islink(os.path.join(p, f)) else read(p, f)
        )
        for p, ds, fs in os.walk(d)
        if ".git" not in p.split(os.sep)
        for f in fs
    }


def seed(d):
    craft(d, "init")
    for i in range(6):
        write(d, f"d{i % 2}/f{i}", f"{i}\n" * 30)
    write(d, "a", "1\n2\n3\n4\n5\n6\n7\n8\n9\n")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "one", env=at(0))
    craft(d, "switch", "-c", "x")
    write(d, "a", "1\n2\n3\n4\n5\n6\n7\n8\nnine\n")
    write(d, "new", "n\n")
    os.unlink(d + "/d0/f0")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "x", env=at(1))
    craft(d, "switch", "main")
    write(d, "a", "one\n2\n3\n4\n5\n6\n7\n8\n9\n")
    craft(d, "commit", "-am", "two", env=at(2))
    craft(d, "tag", "-m", "t", "v1", env=at(2))


def crash(d, setup, cmd, check):
    """Run cmd once per write step, stopping at that step. The repository must always be whole, old or new."""
    base = d + "/base"
    os.mkdir(base)
    seed(base)
    setup(base)
    n = 0
    old = git(base, "rev-parse", "HEAD").out
    refs = git(base, "for-each-ref").out
    before = 0
    done = d + "/done"
    shutil.copytree(base, done, symlinks=True)
    craft(done, *cmd, env=at(9))
    new = git(done, "rev-parse", "HEAD").out
    while True:
        n += 1
        w = f"{d}/w"
        shutil.copytree(base, w, symlinks=True)
        r = sh([CRAFT, *cmd], w, ok=False, env={**at(9), "CRAFT_CRASH_AT": str(n)})
        if r.returncode == 0:
            break
        eq(99, r.returncode, f"step {n}: {r.err}")
        locks = [os.path.join(p, f) for p, _, fs in os.walk(w + "/.git") for f in fs if f.endswith(".lock")]
        [os.unlink(l) for l in locks]
        git(w, "fsck", "--strict", "--no-dangling")
        h = git(w, "rev-parse", "HEAD").out
        yes(h in (old, new), f"step {n}: HEAD is neither old nor new")
        before += h == old
        craft(w, "status", "-s")
        git(w, "status")
        check(w, h == new and new != old, n)
        craft(w, "gc")
        git(w, "fsck", "--strict", "--no-dangling")
        craft(w, "fsck")
        shutil.rmtree(w)
    yes(n > 3, "no write steps")
    return f"stopped at each of {n - 1} write steps"


def again(cmd, d):  # after a stop, running the command again finishes the job
    def check(w, moved, n):
        if moved:
            return
        craft(w, *cmd, env=at(9))
        eq(
            git(d + "/done", "rev-parse", "HEAD").out,
            git(w, "rev-parse", "HEAD").out,
            f"second try after step {n}",
        )
        eq("", git(w, "status", "--porcelain").out, f"status after second try, step {n}")

    return check


def edit(w):
    write(w, "d1/f1", "changed\n")
    write(w, "extra", "e\n")


def test_crash_add(d, rng):
    "stopped at any point, add keeps the index readable"
    return crash(
        d,
        edit,
        ["add", "-A"],
        lambda w, m, n: (
            craft(w, "add", "-A"),
            eq("M  d1/f1\nA  extra\n", git(w, "status", "--porcelain").out),
        ),
    )


def test_crash_commit(d, rng):
    "stopped at any point, commit either happened or did not"
    c = ["commit", "-am", "three"]
    return crash(d, lambda w: write(w, "d1/f1", "changed\n"), c, again(c, d))


def test_crash_merge(d, rng):
    "stopped at any point, merge can be undone with reset --hard and done again"

    def check(w, moved, n):
        if not moved:
            craft(w, "reset", "--hard")
            [os.unlink(os.path.join(w, l[3:])) for l in git(w, "status", "--porcelain").out.splitlines()]
            craft(w, "merge", "x", env=at(9))
        eq(git(d + "/done", "rev-parse", "HEAD^{tree}").out, git(w, "rev-parse", "HEAD^{tree}").out)
        eq(tree_of(d + "/done"), tree_of(w), f"files, step {n}")

    return crash(d, lambda w: None, ["merge", "x"], check)


def test_crash_gc(d, rng):
    "stopped at any point, gc loses nothing"
    want = {}

    def check(w, m, n):
        eq(git(d + "/done", "for-each-ref").out, git(w, "for-each-ref").out)
        eq(git(d + "/done", "log", "--all", "--format=%H").out, git(w, "log", "--all", "--format=%H").out)
        eq(tree_of(d + "/done"), tree_of(w))

    return crash(d, lambda w: None, ["gc"], check)


def test_crash_switch(d, rng):
    "stopped at any point, switch leaves committed work intact and can be repeated"

    def check(w, m, n):
        craft(w, "reset", "--hard")
        craft(w, "switch", "x", ok=False)
        git(w, "rev-parse", "main", "x", "v1")

    return crash(d, lambda w: None, ["switch", "x"], check)


def test_crash_branch(d, rng):
    "stopped at any point, deleting a packed branch leaves the others alone"

    def check(w, m, n):
        eq(git(d + "/base", "rev-parse", "main", "v1").out, git(w, "rev-parse", "main", "v1").out)

    return crash(d, lambda w: craft(w, "gc"), ["branch", "-D", "x"], check)


# ---- hostile repositories
def put(d, kind, data):
    return git(d, "hash-object", "-t", kind, "-w", "--stdin", "--literally", inp=data).out.strip()


def entry(mode, name, oid):
    return mode + b" " + name + b"\0" + bytes.fromhex(oid)


def test_hostile_names(d, rng):
    "a repository cannot write into .git, climb out, or follow a link out of the folder"
    git(d, "init", "-q", "r")
    r = d + "/r"
    write(d, "outside/keep", "k")
    b = put(r, "blob", b"#!/bin/sh\ntouch /tmp/pwned\n")
    out = put(r, "blob", os.path.join(d, "outside").encode())
    n = 0
    inner = put(r, "tree", entry(b"100755", b"post-checkout", b))
    hooks = put(r, "tree", entry(b"40000", b"hooks", inner))
    trees = [
        entry(b"40000", name, hooks)
        for name in (
            b".git",
            b".GIT",
            b".Git",
            b"git~1",
            b".git ",
            b".git.",
            b".g\xe2\x80\x8cit",
            b".git::$INDEX_ALLOCATION",
            b"..",
            b".",
            b"",
        )
    ]
    trees += [
        entry(b"100644", name, b)
        for name in (b"../x", b"a/b", b"/etc/x", b"..", b".git", b"x\\..\\..\\y", b".gitmodules\\..\\.git")
    ]
    trees += [
        entry(b"120000", b"a", out) + entry(b"40000", b"a", put(r, "tree", entry(b"100644", b"keep", b)))
    ]  # a link, then a file through it
    for t in trees:
        n += 1
        c = git(r, "commit-tree", put(r, "tree", t), "-m", "x").out.strip()
        write(r, ".git/refs/heads/evil", c + "\n")
        w = f"{d}/w{n}"
        shutil.copytree(r, w)
        res = craft(w, "switch", "evil", ok=False)
        yes(res.returncode, f"hostile tree {n} {t[:30]} was checked out")
        yes(not os.path.exists(w + "/.git/hooks/post-checkout"), "a hook was planted")
        eq(b"k", read(d, "outside/keep"))
        eq([".git"], os.listdir(w))
        craft(w, "fsck", ok=False)
    # the same trick in two steps: the first commit makes the link, the second writes through it
    a = git(r, "commit-tree", put(r, "tree", entry(b"120000", b"a", out)), "-m", "x").out.strip()
    b2 = git(
        r,
        "commit-tree",
        put(r, "tree", entry(b"40000", b"a", put(r, "tree", entry(b"100644", b"keep", b)))),
        "-m",
        "x",
        "-p",
        a,
    ).out.strip()
    write(r, ".git/refs/heads/one", a + "\n")
    write(r, ".git/refs/heads/two", b2 + "\n")
    craft(r, "switch", "one")
    craft(r, "switch", "two")
    eq(b"k", read(d, "outside/keep"))
    yes(not os.path.islink(r + "/a"), "the link stayed")
    craft(r, "switch", "one")
    os.unlink(r + "/a")
    os.symlink(d + "/outside", r + "/a")
    craft(r, "switch", "two", ok=False)
    eq(b"k", read(d, "outside/keep"))
    return f"{n + 2} attacks"


def test_damage(d, rng):
    "every kind of flipped byte is noticed, and never crashes a command"
    seed(d)
    craft(d, "gc")
    write(d, "loose", "l")
    craft(d, "add", "loose")
    g = d + "/.git"
    found = quiet = spare = 0
    targets = [
        os.path.join(p, f) for p, _, fs in os.walk(g) for f in fs if "/objects/" in p + "/" or f == "index"
    ]
    for t in targets:
        good = read(g, os.path.relpath(t, g))
        os.chmod(t, 0o644)
        for _ in range(14 if len(good) > 200 else 6):
            b = bytearray(good)
            if rng.random() < 0.2:
                b = b[: rng.randrange(len(b))]
            else:
                b[rng.randrange(len(b))] ^= 1 << rng.randrange(8)
            with open(t, "wb") as f:
                f.write(b)
            r = craft(d, "fsck", ok=False)
            craft(d, "log", "-p", ok=False)
            craft(d, "status", ok=False)
            found += r.returncode != 0
            quiet += r.returncode == 0
            if r.returncode == 0 and "/objects/" in t:
                yes(git(d, "fsck", ok=False).returncode == 0, f"damage in {t} went unnoticed")
                spare += 1  # unused padding bits after the data
        with open(t, "wb") as f:
            f.write(good)
    craft(d, "fsck")
    yes(quiet == spare, "damage outside the objects went unnoticed")
    return f"{found} noticed, {spare} hit padding that holds no data"


def test_bomb(d, rng):
    "an object that claims to be huge, or unpacks to far more than it says, is refused quickly"
    craft(d, "init")
    for i, (head, body) in enumerate(
        [
            (b"blob 99999999999999\0", b"x"),
            (b"blob 5\0", b"\0" * 50_000_000),
            (b"blob 18446744073709551615\0", b""),
            (b"blob -1\0", b""),
            (b"blob 05\0", b"hello"),
            (b"blub 5\0", b"hello"),
            (b"blob 5", b""),
        ]
    ):
        oid = f"{i:02x}" + "ab" * 19
        write(d, f".git/objects/{oid[:2]}/{oid[2:]}", zlib.compress(head + body))
        r = craft(d, "cat-file", "-p", oid, ok=False)
        eq(1, r.returncode, head)


def test_unsupported(d, rng):
    "repositories that need features craft lacks are refused, not damaged"
    seed(d)
    for add in (
        "[extensions]\n\tobjectformat = sha256\n",
        "[extensions]\n\trefstorage = reftable\n",
        "[core]\n\trepositoryformatversion = 9\n",
        "[core]\n\tbare = true\n",
    ):
        good = read(d, ".git/config")
        write(d, ".git/config", good + add.encode())
        eq(1, craft(d, "status", ok=False).returncode, add)
        write(d, ".git/config", good)
    write(d, ".git/shallow", "x")
    eq(1, craft(d, "log", ok=False).returncode)
    os.unlink(d + "/.git/shallow")
    craft(d, "log")


if __name__ == "__main__":
    main(dict(globals()))
