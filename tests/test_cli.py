"""Everyday use, mistakes, awkward states and running two commands at once."""

import os, resource, shutil, threading
from lib import *


def repo(d):
    craft(d, "init")
    write(d, "a.txt", "one\ntwo\n")
    write(d, "dir/b.txt", "b\n")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "first", env=at(0))


def no(d, *a, say=None):
    r = craft(d, *a, ok=False)
    yes(r.returncode == 1, f"{a} should fail, gave {r.returncode}: {r.out}{r.err}")
    if say:
        yes(say in r.err, f"{a} said: {r.err}")
    return r


def test_mistakes(d, rng):
    "mistakes give a clear message, a failing exit code and change nothing"
    no(d, "status", say="not inside a repository")
    repo(d)
    before = git(d, "rev-parse", "HEAD").out
    no(d, "nonsense", say="no command")
    no(d, "add", say="missing")
    no(d, "add", "nope", say="no file")
    no(d, "add", "../x", say="outside")
    no(d, "commit", "-m", "x", say="nothing to commit")
    no(d, "commit", "-m", "  \n", say="empty")
    no(d, "commit", "--bogus", say="unknown option")
    no(d, "switch", "nope", say="no branch")
    no(d, "switch", "-c", "a..b")
    no(d, "switch", "-c", "-x")
    no(d, "branch", "main")
    no(d, "branch", "x.lock")
    no(d, "branch", "-d", "main", say="you are on")
    no(d, "merge", "nope")
    no(d, "merge", "--abort", say="no merge")
    no(d, "log", "nope")
    no(d, "show", "deadbeef")
    no(d, "rm", "nope")
    no(d, "rm", "dir", say="-r")
    no(d, "restore", "nope")
    no(d, "push", say="no remote")
    no(d, "clone", "git@github.com:a/b", say="https")
    no(d, "clone", "file:///etc")
    eq(before, git(d, "rev-parse", "HEAD").out)
    eq("", git(d, "status", "--porcelain").out)


def test_protects_work(d, rng):
    "switching, merging and removing refuse to lose uncommitted work"
    repo(d)
    craft(d, "switch", "-c", "x")
    write(d, "a.txt", "changed\n")
    write(d, "new", "theirs\n")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "x")
    craft(d, "switch", "main")
    write(d, "a.txt", "mine\n")
    r = no(d, "switch", "x", say="would be lost")
    yes("a.txt" in r.err and "new" not in r.err, r.err)
    no(d, "merge", "x", say="would be lost")
    eq(b"mine\n", read(d, "a.txt"))
    no(d, "rm", "a.txt", say="not committed")
    craft(d, "restore", "a.txt")
    write(d, "new", "my untracked file\n")
    no(d, "switch", "x", say="new")
    eq(b"my untracked file\n", read(d, "new"))
    eq(b"one\ntwo\n", read(d, "a.txt"))
    write(d, "new", "theirs\n")
    craft(d, "switch", "x")
    craft(d, "switch", "main")
    write(d, "dir/b.txt", "kept\n")
    craft(d, "switch", "x")
    eq(b"kept\n", read(d, "dir/b.txt"))
    os.unlink(os.path.join(d, "new"))
    os.mkdir(os.path.join(d, "new"))
    write(d, "new/precious", "p")
    craft(d, "restore", "dir/b.txt")
    eq(b"p", read(d, "new/precious"))
    craft(d, "branch", "y", "main")
    no(d, "branch", "-d", "x")
    craft(d, "commit", "-am", "drop")
    craft(d, "switch", "main")
    no(d, "branch", "-d", "x", say="not merged")
    craft(d, "branch", "-D", "x")


def test_merge_needs_name(d, rng):
    "with no name set, merge and cherry-pick refuse before touching any file"
    repo(d)
    craft(d, "switch", "-c", "x")
    write(d, "theirs", "x\n")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "x")
    craft(d, "switch", "main")
    who = {f"GIT_{a}_{b}": "" for a in ("AUTHOR", "COMMITTER") for b in ("NAME", "EMAIL")}
    refs = git(d, "for-each-ref").out

    def refused(*cmd):
        r = craft(d, *cmd, ok=False, env=who)
        yes(r.returncode and "who are you" in r.err, r.err)
        eq("", git(d, "status", "--porcelain").out, cmd)
        eq(refs, git(d, "for-each-ref").out, cmd)
        yes(not os.path.exists(d + "/theirs"), "no file was written")
        yes(not os.path.exists(d + "/.git/index.lock"), "no lock was left")

    refused("merge", "--no-ff", "x")
    write(d, "ours", "main\n")
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "main")
    refs = git(d, "for-each-ref").out
    refused("merge", "x")
    refused("cherry-pick", "x")
    craft(d, "merge", "x")
    eq("", git(d, "status", "--porcelain").out)
    yes("Already up to date" in craft(d, "merge", "x", env=who).out, "nothing to merge needs no name")
    yes("already here" in craft(d, "cherry-pick", "x", env=who).out, "nothing to pick needs no name")


def test_abort_keeps_edits(d, rng):
    "dropping a merge keeps edits that were there before it"
    repo(d)
    craft(d, "switch", "-c", "x")
    write(d, "a.txt", "x\ntwo\n")
    craft(d, "commit", "-am", "x")
    craft(d, "switch", "main")
    write(d, "a.txt", "m\ntwo\n")
    craft(d, "commit", "-am", "m")
    write(d, "dir/b.txt", "edit\n")
    no(d, "merge", "x")
    yes(b"<<<<<<< HEAD\nm\n=======\nx\n>>>>>>> x\ntwo\n" == read(d, "a.txt"), str(read(d, "a.txt")))
    no(d, "commit", "-m", "early")
    no(d, "switch", "x")
    no(d, "merge", "x", say="not finished")
    craft(d, "merge", "--abort")
    eq(b"edit\n", read(d, "dir/b.txt"))
    eq(b"m\ntwo\n", read(d, "a.txt"))
    eq(" M dir/b.txt\n", git(d, "status", "--porcelain").out)


def test_subdirectory(d, rng):
    "commands work from inside a subdirectory"
    repo(d)
    s = os.path.join(d, "dir")
    write(d, "dir/c", "c")
    write(d, "e", "e")
    craft(s, "add", ".")
    eq("A  dir/c\n?? e\n", git(d, "status", "--porcelain").out)
    craft(s, "add", "../e")
    craft(s, "restore", "--staged", "c")
    eq("A  e\n?? dir/c\n", git(d, "status", "--porcelain").out)
    write(d, "dir/b.txt", "zz")
    craft(s, "restore", "b.txt")
    eq(b"b\n", read(d, "dir/b.txt"))
    craft(s, "add", os.path.join(os.path.realpath(d), "dir/c"))
    yes("dir/c" in craft(s, "diff", "--staged", "c").out, "diff")


def test_names(d, rng):
    "names such as HEAD~2, main^{tree}, v1, HEAD@{1}, main:file and short ids mean what they mean in Git"
    repo(d)
    for i in range(6):
        write(d, "a.txt", str(i))
        craft(d, "commit", "-am", f"c{i}", env=at(i + 1))
    craft(d, "tag", "v1", "HEAD~3")
    craft(d, "tag", "-m", "note", "v2")
    craft(d, "switch", "-c", "x", "HEAD~2")
    write(d, "q", "q")
    craft(d, "add", "q")
    craft(d, "commit", "-m", "q")
    craft(d, "switch", "main")
    craft(d, "merge", "x")
    craft(d, "gc")
    full = git(d, "rev-parse", "HEAD~1").out.strip()
    for n in [
        "HEAD",
        "main",
        "@",
        "HEAD~2",
        "HEAD^",
        "HEAD^2",
        "HEAD^2~1",
        "HEAD^^",
        "v1",
        "v2",
        "v2^{}",
        "v2^{commit}",
        "main^{tree}",
        "HEAD@{1}",
        "main@{1}",
        "HEAD:a.txt",
        "v1:dir/b.txt",
        "HEAD:dir",
        full[:8],
        "refs/heads/x",
        "heads/x",
        "HEAD~0",
    ]:
        eq(git(d, "rev-parse", n).out, craft(d, "rev-parse", n).out, n)
    for n in ["HEAD~99", "HEAD^3", "v9", "main:nope", "HEAD@{99}", "", "abc", "HEAD~x"]:
        no(d, "rev-parse", n)
    git(d, "fsck", "--strict")
    eq(git(d, "cat-file", "-p", "v2").out, craft(d, "cat-file", "-p", "v2").out)
    eq(git(d, "ls-tree", "-r", "HEAD").out, craft(d, "ls-tree", "-r").out)
    eq(git(d, "reflog", "--no-decorate", "--abbrev=7").out.count("\n"), craft(d, "reflog").out.count("\n"))
    eq(git(d, "merge-base", "main", "x").out, craft(d, "merge-base", "main", "x").out)
    eq(
        git(d, "log", "--oneline", "--no-decorate", "--abbrev=7", "v1..main").out,
        craft(d, "log", "--oneline", "v1..main").out,
    )


def test_detach_log(d, rng):
    "visiting a commit is written to the reflog as Git writes it"
    a, b = d + "/a", d + "/b"
    os.mkdir(a)
    repo(a)
    craft(a, "commit", "--allow-empty", "-m", "second", env=at(1))
    shutil.copytree(a, b)
    for to in ("HEAD~1", "main"):
        git(a, "switch", "-q", "--detach", to, env=at(2))
        craft(b, "switch", "--detach", to, env=at(2))
    eq(read(a, ".git/logs/HEAD"), read(b, ".git/logs/HEAD"))
    eq(git(a, "rev-parse", "HEAD@{1}").out, craft(b, "rev-parse", "HEAD@{1}").out)


def test_config_header(d, rng):
    "a section header with no name is skipped without touching other memory"
    repo(d)
    write(d, ".git/config", b'["x"]\n\ty = 1\n' + read(d, ".git/config"))
    craft(d, "status")


def test_config_include(d, rng):
    "settings in included files are found, and the last one wins, as in Git"
    repo(d)
    home = ENV["HOME"]
    who = {f"GIT_{a}_{b}": "" for a in ("AUTHOR", "COMMITTER") for b in ("NAME", "EMAIL")}
    write(home, "cfg/id", "[user]\n\tname = Included\n\temail = i@example.com\n[include]\n\tpath = more\n")
    write(home, "cfg/more", "[user]\n\temail = more@example.com\n")
    inc = "[include]\n\tpath = cfg/id\n"
    for i, text in enumerate(
        (
            inc,
            "[include]\n\tpath = ~/cfg/id\n",
            "[include]\n\tPath = nowhere\n\tpath = " + home + "/cfg/id\n",
            inc + "[user]\n\tname = After\n",
            "[user]\n\tname = Before\n" + inc,
        )
    ):
        write(home, ".gitconfig", text)
        craft(d, "commit", "--allow-empty", "-m", str(i), env=who)
        want = "".join(git(d, "config", k).out for k in ("user.name", "user.email"))
        eq(want, git(d, "log", "-1", "--format=%an%n%ae").out, text)
    write(home, ".gitconfig", "[include]\n\tpath = .gitconfig\n")
    no(d, "commit", "--allow-empty", "-m", "loop", say="include")


def test_failed_switch(d, rng):
    "a switch that cannot write a file leaves no temporary file beside it"
    repo(d)
    craft(d, "switch", "-c", "x")
    write(d, "big", "a line\n" * 30000)
    craft(d, "add", "-A")
    craft(d, "commit", "-m", "big")
    craft(d, "switch", "main")
    r = subprocess.run(
        [CRAFT, "switch", "x"],
        cwd=d,
        env=ENV,
        capture_output=True,
        restore_signals=False,  # Python ignores SIGXFSZ, so the write fails as it would on a full disk
        preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_FSIZE, (50000, 50000)),
    )
    yes(r.returncode == 1 and b"write failed" in r.stderr, f"{r.returncode} {r.stderr}")
    eq("", git(d, "status", "--porcelain").out)


def test_two_at_once(d, rng):
    "many commands at once never corrupt the repository or lose a commit"
    repo(d)
    results = []
    wrong = []

    def work(i):
        for k in range(6):
            r = craft(d, "commit", "--allow-empty", "-m", f"w{i}-{k}", ok=False)
            results.append((f"w{i}-{k}", r.returncode, r.err))
            for c in (["status", "-s"], ["log"], ["gc"] if k == 3 else ["fsck"]):
                r = craft(d, *c, ok=False)
                wrong.append((c, r.err)) if r.returncode else None

    ts = [threading.Thread(target=work, args=(i,)) for i in range(6)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    eq([], wrong, "readers never see a half-finished state")
    log = set(git(d, "log", "--format=%s").out.split())
    good = {n for n, c, _ in results if c == 0}
    eq(good | {"first"}, log, "commits reported as done")
    git(d, "fsck", "--strict")
    yes(
        all("lock" in e or "moved" in e or "changed" in e for _, c, e in results if c),
        str([e for _, c, e in results if c and not ("lock" in e or "changed" in e)][:3]),
    )
    return f"{len(good)} commits went in, {len(results) - len(good)} were told to try again"


def test_racy(d, rng):
    "an edit in the same instant as a save, with the same size, is still noticed"
    repo(d)
    p = os.path.join(d, "a.txt")
    for i in range(40):
        write(d, "a.txt", f"v{i:03}a\n")
        craft(d, "add", "a.txt")
        write(d, "a.txt", f"v{i:03}b\n")
        eq("M", craft(d, "status", "-s").out[1], "edit seen")
    st = os.stat(p)
    craft(d, "add", "a.txt")
    write(d, "a.txt", "v999z\n")
    os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
    eq("M", craft(d, "status", "-s").out[1], "edit with its time put back")


def test_output(d, rng):
    "a full disk or closed pipe is reported, and the graph is drawn"
    repo(d)
    craft(d, "switch", "-c", "x")
    craft(d, "commit", "--allow-empty", "-m", "x", env=at(1))
    craft(d, "switch", "main")
    craft(d, "commit", "--allow-empty", "-m", "m", env=at(2))
    craft(d, "merge", "x", env=at(3))
    g = craft(d, "log", "--graph", "--oneline").out
    eq(["● ", "├─╮ ", "●"], [g.split("\n")[0][:2], g.split("\n")[1][:4], g.split("\n")[2][:1]], g)
    if os.path.exists("/dev/full"):
        with open("/dev/full", "w") as f:
            r = subprocess.run([CRAFT, "log"], cwd=d, stdout=f, stderr=subprocess.PIPE, env=ENV)
            eq(1, r.returncode, "log to a full disk")


if __name__ == "__main__":
    main(dict(globals()))
