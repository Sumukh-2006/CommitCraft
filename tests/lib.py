"""Shared helpers. Every test runs in its own empty directory with a fixed clock and identity."""

import os, random, shutil, subprocess, sys, tempfile, traceback

CRAFT = os.path.abspath(os.environ.get("CRAFT", "build/craft-check"))
SEED = int(os.environ.get("SEED", "1"))
ROUNDS = int(os.environ.get("ROUNDS", "1"))
ENV = {
    **{k: v for k, v in os.environ.items() if not k.startswith(("GIT_", "CRAFT_"))},
    "GIT_AUTHOR_NAME": "Asha Rao",
    "GIT_AUTHOR_EMAIL": "asha@example.com",
    "GIT_COMMITTER_NAME": "Asha Rao",
    "GIT_COMMITTER_EMAIL": "asha@example.com",
    "GIT_CONFIG_NOSYSTEM": "1",
    "GIT_TERMINAL_PROMPT": "0",
    "LC_ALL": "C",
    "TZ": "UTC",
    "ASAN_OPTIONS": "detect_leaks=0",
}


class Fail(Exception):
    pass


def sh(cmd, cwd, ok=True, inp=None, env=None, raw=False):
    r = subprocess.run(
        cmd, cwd=cwd, input=inp, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env={**ENV, **(env or {})}
    )
    if r.returncode < 0 or b"Sanitizer" in r.stderr or b"runtime error" in r.stderr:
        raise Fail(f"{cmd} crashed ({r.returncode})\n{r.stderr.decode(errors='replace')[-3000:]}")
    if ok and r.returncode:
        raise Fail(
            f"{cmd} failed ({r.returncode})\n{r.stdout.decode(errors='replace')[-800:]}{r.stderr.decode(errors='replace')[-1500:]}"
        )
    r.out = r.stdout if raw else r.stdout.decode(errors="surrogateescape")
    r.err = r.stderr.decode(errors="replace")
    return r


def craft(cwd, *a, **k):
    return sh([CRAFT, *a], cwd, **k)


def git(cwd, *a, **k):
    return sh(
        [
            "git",
            "-c",
            "core.quotePath=true",
            "-c",
            "init.defaultBranch=main",
            "-c",
            "advice.detachedHead=false",
            "-c",
            "gc.auto=0",
            "-c",
            "maintenance.auto=false",
            *a,
        ],
        cwd,
        **k,
    )


def eq(a, b, what=""):
    if a != b:
        raise Fail(f"{what}: these differ\n--- expected\n{a!r:.1500}\n--- got\n{b!r:.1500}")


def yes(c, what):
    if not c:
        raise Fail(what)


def at(n):
    return {
        "GIT_AUTHOR_DATE": f"{1700000000 + n * 60} +0530",
        "GIT_COMMITTER_DATE": f"{1700000000 + n * 60} +0530",
    }


def write(d, name, data):
    p = os.path.join(d, name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def read(d, name):
    with open(os.path.join(d, name), "rb") as f:
        return f.read()


def main(tests):
    """Run tests given as functions of (directory, random source). Prints one line each."""
    want = sys.argv[1:]
    bad = 0
    done = 0
    for name, fn in tests.items():
        if not name.startswith("test_") or (want and name not in want):
            continue
        home = tempfile.mkdtemp(prefix="craft-")
        ENV["HOME"] = home
        d = os.path.join(home, "w")
        os.mkdir(d)
        done += 1
        try:
            note = fn(d, random.Random(f"{SEED}-{name}"))
            print(f"ok    {fn.__doc__ or name}{f'  ({note})' if note else ''}", flush=True)
        except Exception as e:
            bad += 1
            print(
                f"FAIL  {fn.__doc__ or name}  [{name}, SEED={SEED}, kept in {home}]\n"
                + (str(e) if isinstance(e, Fail) else traceback.format_exc()),
                flush=True,
            )
            continue
        subprocess.run(["chmod", "-R", "u+w", home])
        shutil.rmtree(home)
    print(f"{done - bad} passed, {bad} failed")
    sys.exit(bad > 0)
