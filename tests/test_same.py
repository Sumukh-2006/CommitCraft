"""Do the same thing in Git and in craft, then compare everything both of them stored."""

import os, shutil
from lib import *

NAMES = [
    "a.txt",
    "b.txt",
    "src/main.c",
    "src/util/x.c",
    "src/util/y.c",
    "docs/a b.md",
    "docs/\u00e9t\u00e9.md",
    "src.c",
    "src-old/z",
    "run.sh",
    "deep/1/2/3/4.txt",
]


def text(rng, n=None):
    return "".join(
        f"{rng.choice(['alpha', 'beta', 'gamma', 'delta', '', '}', '    return 0;'])} {rng.randint(0, 9) if rng.random() < 0.6 else ''}\n"
        for _ in range(rng.randint(0, 40) if n is None else n)
    )


def tweak(rng, s):
    l = s.splitlines(True)
    for _ in range(rng.randint(1, 4)):
        i = rng.randint(0, len(l))
        k = rng.random()
        if k < 0.4:
            l[i:i] = [f"new {rng.randint(0, 999)}\n"]
        elif k < 0.7 and l:
            del l[min(i, len(l) - 1)]
        elif l:
            l[min(i, len(l) - 1)] = f"edit {rng.randint(0, 999)}\n"
    if rng.random() < 0.1 and l:
        l[-1] = l[-1].rstrip("\n")
    return "".join(l)


def compare(g, c, step, log):
    ctx = f"after step {step}\n" + "\n".join(log[-12:])
    eq(
        git(g, "rev-parse", "HEAD", ok=False).out,
        git(c, "rev-parse", "HEAD", ok=False).out,
        "commit id " + ctx,
    )
    eq(git(g, "ls-files", "-s").out, git(c, "ls-files", "-s").out, "index " + ctx)
    want = sorted(git(g, "-c", "status.renames=false", "status", "--porcelain").out.splitlines())
    eq(want, sorted(craft(c, "status", "-s").out.splitlines()), "craft status " + ctx)
    eq(
        want,
        sorted(git(c, "-c", "status.renames=false", "status", "--porcelain").out.splitlines()),
        "git status in craft's copy " + ctx,
    )


def session(d, rng, steps):
    g, c = os.path.join(d, "g"), os.path.join(d, "c")
    log = []
    merges = clashes = commits = 0
    os.mkdir(g)
    os.mkdir(c)
    git(g, "init", "-q")
    craft(c, "init")
    branches = ["main"]
    cur = "main"

    def both(git_args, craft_args, env=None, same_exit=True):
        log.append(f"git {' '.join(git_args)}   |   craft {' '.join(craft_args)}")
        a = git(g, *git_args, ok=False, env=env)
        b = craft(c, *craft_args, ok=False, env=env)
        if same_exit and (a.returncode == 0) != (b.returncode == 0):
            raise Fail(
                f"one failed: git {a.returncode} {a.out}{a.err}\ncraft {b.returncode} {b.out}{b.err}\n"
                + "\n".join(log[-12:])
            )
        return a, b

    def edit():
        n = rng.choice(NAMES)
        k = rng.random()
        log.append(f"edit {n} {k:.2f}")
        for r in (g, c):
            p = os.path.join(r, n)
            up = os.path.dirname(p)
            while len(up) > len(r):
                if os.path.lexists(up) and not os.path.isdir(up):
                    os.unlink(up)
                up = os.path.dirname(up)
            if os.path.isdir(p) and not os.path.islink(p):
                shutil.rmtree(p)
        old = (
            read(g, n).decode()
            if os.path.isfile(os.path.join(g, n)) and not os.path.islink(os.path.join(g, n))
            else None
        )
        new = text(rng) if old is None else tweak(rng, old)
        mode = rng.choice([0o644, 0o755]) if rng.random() < 0.2 else None
        for r in (g, c):
            p = os.path.join(r, n)
            if k < 0.15:
                if os.path.lexists(p):
                    os.unlink(p)
            elif k < 0.2:
                if os.path.lexists(p):
                    os.unlink(p)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                os.symlink("a.txt" if k < 0.18 else "nowhere", p)
            else:
                if os.path.islink(p):
                    os.unlink(p)
                write(r, n, new)
                if mode:
                    os.chmod(p, mode)

    for step in range(steps):
        k = rng.random()
        env = at(step)
        if k < 0.35:
            edit()
        elif k < 0.45:
            n = rng.choice(NAMES)
            both(["add", "--", n], ["add", "--", n])
        elif k < 0.52:
            both(["add", "-A"], ["add", "-A"])
        elif k < 0.70:
            both(["add", "-A"], ["add", "-A"])
            a, _ = both(
                ["commit", "-qm", f"step {step}\n\nbody  \n\n\n"],
                ["commit", "-m", f"step {step}\n\nbody  \n\n\n"],
                env,
            )
            commits += a.returncode == 0
        elif commits == 0:
            continue
        elif k < 0.75:
            n = f"b{len(branches)}"
            branches.append(n)
            both(["switch", "-qc", n], ["switch", "-c", n])
            cur = n
        elif k < 0.83:
            both(["add", "-A"], ["add", "-A"])
            both(["commit", "-qm", "save"], ["commit", "-m", "save"], env)
            cur = rng.choice(branches)
            both(["switch", "-q", cur], ["switch", cur], env)
        elif k < 0.93:
            both(["add", "-A"], ["add", "-A"])
            both(["commit", "-qm", "save"], ["commit", "-m", "save"], env)
            o = rng.choice(branches)
            pick = rng.random() < 0.3
            if pick:
                a, b = both(
                    ["-c", "merge.renames=false", "cherry-pick", o], ["cherry-pick", o], env, same_exit=False
                )
            else:
                a, b = both(["-c", "merge.renames=false", "merge", "-q", "--no-edit", o], ["merge", o], env)
            if pick and "empty" in a.err + a.out:
                git(g, "cherry-pick", "--skip", ok=False)
                yes("already here" in b.out, f"empty pick: {b.out}{b.err}")
            elif a.returncode and not any(
                os.path.exists(f"{g}/.git/{h}_HEAD") for h in ("MERGE", "CHERRY_PICK")
            ):  # refused before it began
                yes(b.returncode, "git refused, craft did not\n" + a.err + b.out + "\n".join(log[-12:]))
            elif a.returncode:
                yes(
                    b.returncode,
                    "git found a conflict, craft did not\n" + a.out + a.err + b.out + "\n".join(log[-12:]),
                )
                clashes += 1
                eq(
                    git(g, "ls-files", "-u").out,
                    git(c, "ls-files", "-u").out,
                    "conflict stages\n" + "\n".join(log[-8:]),
                )
                if rng.random() < 0.5:
                    git(
                        g,
                        "cherry-pick" if os.path.exists(g + "/.git/CHERRY_PICK_HEAD") else "merge",
                        "--abort",
                    )
                    craft(c, "merge", "--abort")
                else:  # settle on the same files, then let craft and git both finish
                    for e in os.listdir(c):
                        if e != ".git":
                            p = os.path.join(c, e)
                            shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.unlink(p)
                    for e in os.listdir(g):
                        if e != ".git":
                            s = os.path.join(g, e)
                            shutil.copytree(s, os.path.join(c, e), symlinks=True) if os.path.isdir(
                                s
                            ) and not os.path.islink(s) else shutil.copy2(
                                s, os.path.join(c, e), follow_symlinks=False
                            )
                    both(["add", "-A"], ["add", "-A"])
                    git(g, "commit", "-qm", "settled", "--allow-empty", env=env)
                    craft(c, "commit", "-m", "settled", "--allow-empty", env=env)
            else:
                merges += 1
        elif k < 0.95:
            both(["reset", "-q", "--hard"], ["reset", "--hard"])
        elif k < 0.97:
            both(["reset", "-q", "HEAD~1"], ["reset", "HEAD~1"])
        elif k < 0.98:
            craft(c, "gc")
        else:
            git(c, "gc", "-q", "--prune=now")
        compare(g, c, step, log)
    if commits:
        eq(
            git(g, "log", "--format=%H", "--date-order").out.split(),
            git(c, "log", "--format=%H", "--date-order").out.split(),
            "history",
        )
        eq(
            git(g, "log", "--oneline", "--no-decorate", "--abbrev=7").out,
            craft(c, "log", "--oneline").out,
            "log --oneline",
        )
        eq(git(g, "log", "--no-decorate").out.rstrip("\n"), craft(c, "log").out.rstrip("\n"), "log")
    git(c, "fsck", "--strict", "--no-dangling")
    craft(c, "fsck")
    return commits, merges, clashes, steps


def many(d, rng, n, steps):
    t = [0, 0, 0, 0]
    for i in range(n * ROUNDS):
        w = os.path.join(d, str(i))
        os.mkdir(w)
        t = [a + b for a, b in zip(t, session(w, rng, steps))]
        subprocess.run(["rm", "-rf", w])
    return f"{t[3]} steps, {t[0]} commits, {t[1]} clean merges and {t[2]} with conflicts"


def test_same_1(d, rng):
    "random sessions give the same commit ids, index and status as Git, part 1"
    return many(d, rng, 4, 60)


def test_same_2(d, rng):
    "random sessions, part 2"
    return many(d, rng, 4, 60)


def test_same_3(d, rng):
    "random sessions, part 3"
    return many(d, rng, 4, 60)


def test_same_4(d, rng):
    "random sessions, part 4"
    return many(d, rng, 4, 60)


if __name__ == "__main__":
    main(dict(globals()))
