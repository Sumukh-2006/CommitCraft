"""Diffs, merges and ignore rules, each checked against Git on random input."""

import os
from lib import *


def lines(rng, n, words):
    return [rng.choice(words) + "\n" for _ in range(n)]


def mutate(rng, l, k, words):
    l = list(l)
    for _ in range(k):
        i = rng.randint(0, len(l))
        r = rng.random()
        if r < 0.4:
            l[i:i] = lines(rng, rng.randint(1, 4), words)
        elif r < 0.7:
            del l[i : i + rng.randint(1, 4)]
        else:
            l[i : i + 1] = lines(rng, 1, words)
    return l


def words(rng):
    return [str(i) for i in range(rng.choice([3, 12, 500]))] + ["", "}", "\t{"]


def blob(l, rng):
    s = "".join(l).encode()
    return s[:-1] if s and rng.random() < 0.15 else s


def test_diff(d, rng):
    "git apply accepts craft's diffs, and they rebuild the other version exactly"
    git(d, "init", "-q")
    n = 150
    small = shortest = 0
    made = []
    for i in range(n):
        w = words(rng)
        a = lines(rng, rng.randint(0, 60), w)
        b = mutate(rng, a, rng.randint(0, 8), w)
        a, b = blob(a, rng), blob(b, rng)
        if rng.random() < 0.05:
            b += b"\0bin"
        made.append((a, b))
        write(d, f"f {i}.txt" if i % 5 == 0 else f"f{i}\u00e9.c" if i % 7 == 0 else f"f{i}", a)
    names = sorted(os.listdir(d))
    names.remove(".git")
    git(d, "add", "-A")
    git(d, "commit", "-qm", "a")
    for i, (a, b) in enumerate(made):
        p = f"f {i}.txt" if i % 5 == 0 else f"f{i}\u00e9.c" if i % 7 == 0 else f"f{i}"
        if i % 11 == 3:
            os.unlink(os.path.join(d, p))
        else:
            write(d, p, b)
        if i % 13 == 4 and os.path.exists(os.path.join(d, p)):
            os.chmod(os.path.join(d, p), 0o755)
    git(d, "add", "-A")
    want = git(d, "write-tree").out
    ours = craft(d, "diff", "--staged", raw=True).out
    theirs = git(
        d, "diff", "--cached", "--no-renames", "--no-ext-diff", "--diff-algorithm=minimal", raw=True
    ).out
    count = lambda t: sum(
        1 for x in t.split(b"\n") if x[:1] in b"+-" and x and not x.startswith((b"+++", b"---"))
    )
    git(d, "commit", "-qm", "b")
    eq(ours, craft(d, "diff", "HEAD~1", "HEAD", raw=True).out, "diff of two commits")
    parts = [b"diff --git" + x for x in ours.split(b"diff --git")[1:]]
    keep = b"".join(x for x in parts if b"Binary files" not in x)
    skipped = [x for x in parts if b"Binary files" in x]
    git(d, "reset", "-q", "--hard", "HEAD~1")
    git(d, "apply", "--index", "--whitespace=nowarn", "-", inp=keep)
    left = git(d, "diff-index", "--cached", "--name-only", want.strip()).out.split("\n")
    eq(len(left) - 1, len(skipped), "files still different after applying")
    yes(
        count(ours) <= count(theirs) * 1.01 + 2,
        f"diffs are longer than the shortest: {count(ours)} against {count(theirs)}",
    )
    return f"{len(parts)} files, {count(ours)} changed lines; Git's minimal mode finds {count(theirs)}"


def test_big_diff(d, rng):
    "a large rewrite is still diffed quickly and correctly"
    git(d, "init", "-q")
    w = [str(i) for i in range(100000)]
    a = lines(rng, 30000, w)
    write(d, "x", "".join(a))
    git(d, "add", "x")
    write(d, "x", "".join(lines(rng, 30000, w)))
    p = craft(d, "diff", raw=True).out
    want = read(d, "x")
    git(d, "checkout", "-q", "x")
    git(d, "apply", "-", inp=p)
    eq(want == read(d, "x"), True, "applied")


def test_merge_text(d, rng):
    "three-way merges find the same conflicts and clean results as Git"
    git(d, "init", "-q")
    n = 220
    bad = same = 0

    def commit(files, msg, *parents):
        s = "".join(
            f"100644 blob {git(d, 'hash-object', '-w', '--stdin', inp=c).out.strip()}\t{p}\n"
            for p, c in sorted(files.items())
        )
        t = git(d, "mktree", inp=s.encode()).out.strip()
        return git(
            d, "commit-tree", t, "-m", msg, *[y for p in parents for y in ("-p", p)], env=at(0)
        ).out.strip()

    A, B, C = {}, {}, {}
    for i in range(n):
        w = words(rng)
        o = lines(rng, rng.randint(1, 40), w)
        k = rng.randint(1, 3)
        A[f"f{i:03}"], B[f"f{i:03}"], C[f"f{i:03}"] = (
            blob(x, rng) for x in (o, mutate(rng, o, k, w), mutate(rng, o, k, w))
        )
    a = commit(A, "a")
    b = commit(B, "b", a)
    c = commit(C, "c", a)
    out = {}
    for who in ("git", "craft"):
        git(d, "checkout", "-q", "-f", "--detach", b)
        if who == "git":
            git(
                d,
                "-c",
                "merge.conflictStyle=merge",
                "merge",
                "-X",
                "diff-algorithm=myers",
                "-q",
                "--no-edit",
                c,
                ok=False,
            )
        else:
            craft(d, "merge", c, ok=False)
        un = {l.split("\t")[1] for l in git(d, "ls-files", "-u").out.splitlines()}
        out[who] = (un, {f"f{i:03}": read(d, f"f{i:03}") for i in range(n)})
        git(d, "merge", "--abort")
    eq(out["git"][0], out["craft"][0], "files with conflicts")
    wrong = [f for f in A if out["git"][1][f] != out["craft"][1][f]]
    # Files made of very few different lines can have two equally short diffs, which puts a marker elsewhere.
    yes(
        len(wrong) <= n * 0.01 and set(wrong) <= out["git"][0],
        f"text differs: {[(f, out['git'][1][f], out['craft'][1][f]) for f in wrong]}",
    )
    return f"{n} files, {len(out['git'][0])} with conflicts, {n - len(wrong)} the same to the byte"


def test_criss_cross(d, rng):
    "histories that merged each other both ways, and merges that disagree about files and directories"
    done = clash = 0
    for r in range(14):
        w = os.path.join(d, str(r))
        os.mkdir(w)
        git(w, "init", "-q")
        names = ["a", "b", "c/x", "c/y", "c", "d/e/f"]
        wd = [str(i) for i in range(30)]
        t = 0
        for i in ("a", "b", "c/x", "c/y"):
            write(w, i, "".join(lines(rng, 14, wd)))
        git(w, "add", "-A")
        git(w, "commit", "-qm", "0", env=at(0))
        git(w, "branch", "s")

        def change():
            for _ in range(rng.randint(1, 2)):
                n = rng.choice(names)
                p = os.path.join(w, n)
                q = rng.random()
                up = os.path.dirname(p)
                while len(up) > len(w):
                    if os.path.lexists(up) and not os.path.isdir(up):
                        os.unlink(up)
                    up = os.path.dirname(up)
                if q < 0.15 and os.path.lexists(p):
                    subprocess.run(["rm", "-rf", p])
                    continue
                if q < 0.25:
                    subprocess.run(["rm", "-rf", p])
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    os.symlink(str(rng.randint(0, 5)), p)
                    continue
                if os.path.isdir(p):
                    if q > 0.5:
                        continue
                    subprocess.run(["rm", "-rf", p])
                old = open(p).read().splitlines(True) if os.path.isfile(p) else lines(rng, 14, wd)
                if os.path.lexists(p):
                    os.unlink(p)
                write(w, n, "".join(mutate(rng, old, 1, wd)))

        for _ in range(3):
            tips = []
            for b in ("main", "s"):
                t += 1
                git(w, "checkout", "-q", b)
                change()
                git(w, "add", "-A")
                git(w, "commit", "-qm", f"c{t}", "--allow-empty", env=at(t))
                tips.append(git(w, "rev-parse", "HEAD").out.strip())
            for b, o in (
                ("main", tips[1]),
                ("s", tips[0]),
            ):  # merge each into the other, starting from the same two commits
                t += 1
                git(w, "checkout", "-q", b)
                start = git(w, "rev-parse", "HEAD").out.strip()
                res = []
                for who in (0, 1):
                    r1 = (
                        craft(w, "merge", o, ok=False, env=at(t))
                        if who
                        else git(
                            w,
                            "-c",
                            "merge.renames=false",
                            "-c",
                            "merge.directoryRenames=false",
                            "merge",
                            "-X",
                            "diff-algorithm=myers",
                            "--no-edit",
                            "-q",
                            o,
                            ok=False,
                            env=at(t),
                        )
                    )
                    stages = git(w, "ls-files", "-s").out
                    res.append((bool(r1.returncode), stages))
                    if not who:
                        git(w, "reset", "-q", "--hard", start)
                        git(w, "clean", "-fdq")
                eq(res[0], res[1], f"round {r}, step {t}: merging {o[:7]} into {start[:7]} in {w}")
                done += 1
                clash += res[0][0]
                if res[1][0]:
                    git(w, "add", "-A")
                    git(w, "commit", "-qm", "settled", env=at(t))
    return f"{done} merges, {clash} with conflicts, same index every time"


def test_ignore(d, rng):
    ".gitignore patterns choose the same files as Git"
    n = 0
    seen = 0
    for r in range(12):
        w = os.path.join(d, str(r))
        os.mkdir(w)
        git(w, "init", "-q")
        parts = ["a", "b", "ab", "foo", "foo.o", "x.c", "build", "a b", "[z]", "t1"]
        for _ in range(60):
            p = "/".join(rng.choice(parts) + ("d" if i else "") for i in range(rng.randint(1, 4))[::-1])
            write(w, p, "x") if not any(
                os.path.isfile(os.path.join(w, *p.split("/")[:k])) for k in range(1, 5)
            ) and not os.path.isdir(os.path.join(w, p)) else None
        bits = [
            "*",
            "**",
            "a",
            "b",
            "?",
            "foo",
            "*.o",
            "*.c",
            "[ab]",
            "[!a]*",
            "build",
            "ad",
            "food",
            "buildd",
            "a*",
            "*d",
            "t[0-9]",
            "[[:digit:]]*",
            "\\[z\\]",
            "a\\ b",
            "**d",
            "x.*",
            "abd",
        ]
        for where in ("", rng.choice(parts) + "d/", rng.choice(parts) + "d/"):
            if where and not os.path.isdir(os.path.join(w, where)):
                continue
            pats = [
                ("!" if rng.random() < 0.25 else "")
                + ("/" if rng.random() < 0.2 else "")
                + "/".join(rng.choice(bits) for _ in range(rng.choice([1, 1, 1, 2, 3])))
                + ("/" if rng.random() < 0.25 else "")
                + ("  " if rng.random() < 0.1 else "")
                for _ in range(rng.randint(1, 5))
            ]
            write(
                w,
                where + ".gitignore",
                "# note\n\n" + "\n".join(pats) + ("\r\n" if rng.random() < 0.2 else "\n"),
            )
            n += len(pats)
        write(w, ".git/info/exclude", "*.bak\n")
        a = sorted(git(w, "status", "--porcelain").out.splitlines())
        b = sorted(craft(w, "status", "-s").out.splitlines())
        eq(a, b, f"status in {w}")
        craft(w, "add", "-A")
        ours = git(w, "ls-files").out
        git(w, "rm", "-rq", "--cached", "--ignore-unmatch", ".")
        git(w, "add", "-A")
        eq(git(w, "ls-files").out, ours, f"add -A in {w}")
        seen += ours.count("\n")
    return f"{n} patterns, {seen} files kept"


if __name__ == "__main__":
    main(dict(globals()))
