"""clone, fetch, pull and push against Git's own server, and against servers that misbehave."""

import os, shutil, signal, time
from lib import *
from server import serve


def origin(d, rng, commits=30):
    """A bare repository on the server, and a normal copy to work in."""
    w = os.path.join(d, "work")
    git(d, "init", "-q", w)
    body = [f"line {i}\n" for i in range(200)]
    for i in range(commits):
        body[rng.randrange(200)] = f"edit {i}\n"
        write(w, "big.txt", "".join(body))
        write(w, f"dir{i % 4}/f{i % 9}.txt", f"{i}\n" * 20)
        git(w, "add", "-A")
        git(w, "commit", "-qm", f"c{i}", env=at(i))
        if i == 10:
            git(w, "tag", "light")
            git(w, "tag", "-a", "v1", "-m", "one", env=at(i))
            git(w, "branch", "old")
    git(d, "clone", "-q", "--bare", w, "srv/r.git")
    git(os.path.join(d, "srv/r.git"), "config", "http.receivepack", "true")
    git(w, "remote", "add", "origin", os.path.join(d, "srv/r.git"))
    return w, os.path.join(d, "srv/r.git")


def test_clone(d, rng):
    "a clone matches Git's clone: files, branches, tags and history"
    w, bare = origin(d, rng)
    s = serve(d + "/srv")
    craft(d, "clone", s.url + "/r.git", "c")
    git(d, "clone", "-q", s.url + "/r.git", "g")
    c, g = d + "/c", d + "/g"
    git(c, "fsck", "--strict")
    eq(git(g, "status", "-sb").out, git(c, "status", "-sb").out)
    eq(git(g, "for-each-ref").out, git(c, "for-each-ref").out)
    eq(git(g, "log", "--format=%H").out, git(c, "log", "--format=%H").out)
    eq(git(g, "ls-files", "-s").out, git(c, "ls-files", "-s").out)
    eq("Up to date with origin/main", craft(c, "status").out.split("\n")[1])
    eq("Already up to date.\n", craft(c, "fetch").out)
    os.mkdir(d + "/full")
    write(d, "full/x", "")
    yes(craft(d, "clone", s.url + "/r.git", "full", ok=False).returncode, "clone into a full directory")
    yes("no repository" in craft(d, "clone", s.url + "/none.git", ok=False).err, "404")
    git(d, "init", "-q", "--bare", "srv/empty.git")
    craft(d, "clone", s.url + "/empty.git")
    write(d, "empty/a", "a")


def test_no_name(d, rng):
    "with no name set, clone, switch and a simple pull work, but nothing can be committed"
    w, bare = origin(d, rng)
    s = serve(d + "/srv")
    who = {f"GIT_{a}_{b}": "" for a in ("AUTHOR", "COMMITTER") for b in ("NAME", "EMAIL")}
    craft(d, "clone", s.url + "/r.git", "c", env=who)
    c = d + "/c"
    eq(git(bare, "rev-parse", "main").out, git(c, "rev-parse", "HEAD").out)
    eq("", git(c, "status", "--porcelain").out)
    yes("unknown <unknown@localhost>" in read(c, ".git/logs/HEAD").decode(), "the reflog has a placeholder")
    craft(c, "switch", "-c", "side", env=who)
    craft(c, "switch", "main", env=who)
    write(w, "more.txt", "more\n")
    git(w, "add", "-A")
    git(w, "commit", "-qm", "more")
    git(w, "push", "-q", "origin", "main")
    craft(c, "pull", env=who)
    eq(git(bare, "rev-parse", "main").out, git(c, "rev-parse", "HEAD").out)
    git(c, "reflog", "show", "HEAD")
    git(c, "fsck", "--strict")
    refs = git(c, "for-each-ref").out
    write(c, "mine.txt", "mine\n")
    craft(c, "add", "-A", env=who)
    for cmd in (("commit", "-m", "x"), ("tag", "-m", "x", "v9")):
        r = craft(c, *cmd, ok=False, env=who)
        yes(r.returncode and "who are you" in r.err, r.err)
    eq(refs, git(c, "for-each-ref").out)
    eq("A  mine.txt\n", git(c, "status", "--porcelain").out)


def test_round_trip(d, rng):
    "push from craft, change it with Git, pull it back, and refuse to overwrite others' work"
    w, bare = origin(d, rng)
    s = serve(d + "/srv")
    craft(d, "clone", s.url + "/r.git", "c")
    c = d + "/c"
    for i in range(5):
        write(c, "mine.txt", f"{i}\n" * 9)
        craft(c, "add", "-A")
        craft(c, "commit", "-m", f"mine {i}", env=at(100 + i))
        craft(c, "push")
        eq(git(c, "rev-parse", "HEAD").out, git(bare, "rev-parse", "main").out)
        git(bare, "fsck", "--strict")
        git(w, "pull", "-q", "origin", "main")
        write(w, "yours.txt", f"{i}\n")
        git(w, "add", "-A")
        git(w, "commit", "-qm", f"yours {i}", env=at(200 + i))
        git(w, "push", "-q", "origin", "main")
        if i % 2:  # both sides moved: push is refused, pull merges
            write(c, "both.txt", str(i))
            craft(c, "add", "-A")
            craft(c, "commit", "-m", "both", env=at(300 + i))
            r = craft(c, "push", ok=False)
            yes(r.returncode and "Pull first" in r.err, r.err)
            craft(c, "pull", env=at(300 + i))
            craft(c, "push")
            eq(2, len(git(c, "log", "-1", "--format=%p").out.split()))
        else:
            craft(c, "pull")
            eq(git(w, "rev-parse", "HEAD").out, git(c, "rev-parse", "HEAD").out)
        eq("", git(c, "status", "--porcelain").out)
    craft(c, "switch", "-c", "topic")
    craft(c, "commit", "--allow-empty", "-m", "t")
    craft(c, "push")
    eq(git(c, "rev-parse", "topic").out, git(bare, "rev-parse", "topic").out)
    craft(c, "switch", "old")
    eq("old\n", git(c, "branch", "--show-current").out)
    craft(c, "switch", "topic")
    craft(c, "commit", "--amend", "-m", "t2")
    yes(craft(c, "push", ok=False).returncode, "rewritten history needs --force")
    craft(c, "push", "--force")
    eq(git(c, "rev-parse", "topic").out, git(bare, "rev-parse", "topic").out)
    git(c, "fsck", "--strict")


def test_token(d, rng):
    "a token signs in, and is never sent on to another host"
    w, bare = origin(d, rng, 12)
    s = serve(d + "/srv", token="s3cret")
    r = craft(d, "clone", s.url + "/r.git", "c", ok=False)
    yes(r.returncode and "CRAFT_TOKEN" in r.err and "s3cret" not in r.err, r.err)
    craft(d, "clone", s.url + "/r.git", "c", env={"CRAFT_TOKEN": "s3cret"})
    eq(
        False,
        "s3cret"
        in "".join(
            open(os.path.join(p, f), errors="replace").read()
            for p, _, fs in os.walk(d + "/c/.git")
            for f in fs
        ),
    )
    other = serve(d + "/srv")
    hop = serve(
        d + "/srv",
        hook=lambda h, p, q, b: (
            (302, b"", "text/plain", {"Location": other.url.replace("127.0.0.1", "localhost") + h.path})
            if p.endswith("/info/refs")
            else None
        ),
    )
    craft(d, "clone", hop.url + "/r.git", "c2", env={"CRAFT_TOKEN": "s3cret"})
    yes(len(other.seen) > 1, "the redirect was not followed")
    yes(not any("Authorization" in h for _, _, h in other.seen), "the token went to the redirected host")
    eq(hop.url + "/r.git\n", git(d + "/c2", "config", "remote.origin.url").out, "the address that was asked for")
    craft(d + "/c2", "fetch", env={"CRAFT_TOKEN": "s3cret"})
    yes(not any("Authorization" in h for _, _, h in other.seen), "a later fetch sent the token there")


def test_token_moved(d, rng):
    "a repository that moved on the same host still gets the token"
    w, bare = origin(d, rng, 12)
    s = serve(
        d + "/srv",
        token="s3cret",
        hook=lambda h, p, q, b: (
            (302, b"", "text/plain", {"Location": h.path.replace("/old.git", "/r.git")})
            if p.startswith("/old.git")
            else None
        ),
    )
    craft(d, "clone", s.url + "/old.git", "c", env={"CRAFT_TOKEN": "s3cret"})
    git(d + "/c", "fsck", "--strict")


def test_token_lookalike(d, rng):
    "a host whose name only starts like this machine's never gets the token over plain HTTP"
    proxy = serve(d, hook=lambda *a: (500, b"no", {}))
    for host in ("localhost.example.invalid", "127.0.0.1.example.invalid", "localhostx.invalid"):
        craft(
            d,
            "clone",
            f"http://{host}/r.git",
            ok=False,
            env={"CRAFT_TOKEN": "s3cret", "http_proxy": proxy.url, "no_proxy": ""},
        )
    eq(3, len(proxy.seen), "requests that reached the proxy")
    yes(not any("Authorization" in h for _, _, h in proxy.seen), "the token was sent in the clear")


def test_clone_again(d, rng):
    "a clone that fails or is stopped removes what it made, and nothing else, so it can be run again"
    w, bare = origin(d, rng, 12)
    good = serve(d + "/srv")
    bad = serve(d + "/srv", tamper=lambda p, x: x[:200] if b"packfile" in x[:40] else x)
    craft(d, "clone", bad.url + "/r.git", "c", ok=False)
    yes(not os.path.lexists(d + "/c"), "a failed clone left its folder")
    craft(d, "clone", good.url + "/r.git", "c")
    os.mkdir(d + "/mine")
    craft(d, "clone", bad.url + "/r.git", "mine", ok=False)
    eq([], os.listdir(d + "/mine"), "a folder that was already there stays, empty")
    write(d, "full/x", "keep")
    craft(d, "clone", bad.url + "/r.git", "full", ok=False)
    eq(["x"], os.listdir(d + "/full"))
    slow = serve(d + "/srv", hook=lambda h, p, q, b: time.sleep(5) if b"command=fetch" in b else None)
    for sig in (signal.SIGTERM, signal.SIGINT):
        slow.seen.clear()
        p = subprocess.Popen([CRAFT, "clone", slow.url + "/r.git", "s"], cwd=d, env=ENV, stdout=subprocess.DEVNULL)
        end = time.time() + 20
        while len(slow.seen) < 3 and time.time() < end:
            time.sleep(0.02)
        yes(os.path.isdir(d + "/s/.git"), "the clone had begun")
        p.send_signal(sig)
        eq(-sig, p.wait(20), "stopped by the signal")
        yes(not os.path.lexists(d + "/s"), f"signal {sig} left the folder")


def test_bad_servers(d, rng):
    "cut-off, corrupted and hostile answers are refused and leave nothing behind"
    w, bare = origin(d, rng, 12)
    n = 0

    def refuse(tamper=None, hook=None):
        nonlocal n
        n += 1
        s = serve(d + "/srv", tamper=tamper, hook=hook)
        r = craft(d, "clone", s.url + "/r.git", f"c{n}", ok=False)
        yes(
            r.returncode == 1 and r.err.startswith("craft: "),
            f"bad server {n} was accepted: {r.returncode} {r.out}{r.err}",
        )
        yes(not os.path.lexists(f"{d}/c{n}"), "a refused clone left something behind")
        s.shutdown()

    post = lambda f: (
        lambda path, data: f(data) if path.endswith("git-upload-pack") and b"packfile" in data[:40] else data
    )
    for cut in (30, 200, 0.5, 0.99):
        refuse(post(lambda x: x[: int(len(x) * cut) if cut < 1 else cut]))
    for at_ in (0.2, 0.5, 0.8):
        refuse(
            post(
                lambda x: (
                    x[: int(len(x) * at_)] + bytes([x[int(len(x) * at_)] ^ 64]) + x[int(len(x) * at_) + 1 :]
                )
            )
        )
    refuse(post(lambda x: b"000eERR sorry"))
    refuse(post(lambda x: b"zzzz"))
    refuse(lambda p, x: b"")
    refuse(lambda p, x: b"<html>hello</html>")
    refuse(hook=lambda *a: (500, b"oops", {}))
    refuse(hook=lambda h, p, q, b: (302, b"", "text/plain", {"Location": "file:///etc/passwd"}))
    tree = git(bare, "rev-parse", "main^{tree}").out.strip().encode()
    blob = (
        git(bare, "rev-parse", "main:big.txt").out.strip().encode()
    )  # a branch that points at something that was not sent
    refuse(
        lambda p, x: (
            x.replace(b" refs/heads/main\n", b" refs/heads/main\n003d" + b"12" * 20 + b" refs/heads/lost\n")
            if b"HEAD" in x[:60]
            else x
        )
    )
    evil = serve(
        d + "/srv",
        tamper=lambda p, x: x.replace(b"refs/heads/old", b"refs/heads/../") if b"refs/heads/old" in x else x,
    )
    craft(d, "clone", evil.url + "/r.git", "e")
    eq(
        ["origin/HEAD", "origin/main"],
        sorted(git(d + "/e", "for-each-ref", "--format=%(refname:lstrip=2)", "refs/remotes").out.split()),
    )
    return f"{n} kinds of bad answer"


def test_rejected_push(d, rng):
    "when the server says no to a push, craft says so and keeps its own state"
    w, bare = origin(d, rng, 12)
    s = serve(d + "/srv")
    craft(d, "clone", s.url + "/r.git", "c")
    c = d + "/c"
    write(bare, "hooks/update", "#!/bin/sh\nexit 1\n")
    os.chmod(bare + "/hooks/update", 0o755)
    craft(c, "commit", "--allow-empty", "-m", "x")
    before = git(c, "rev-parse", "origin/main").out
    r = craft(c, "push", ok=False)
    yes(r.returncode and "refused" in r.err, r.err)
    eq(before, git(c, "rev-parse", "origin/main").out)


if __name__ == "__main__":
    main(dict(globals()))
