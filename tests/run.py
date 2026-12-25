"""Run every test, several at a time: python3 tests/run.py [part of a name]..."""

import concurrent.futures, os, re, subprocess, sys, time

here = os.path.dirname(os.path.abspath(__file__))
jobs = []
for f in ("test_same", "test_text", "test_cli", "test_net", "test_safety"):
    for name in re.findall(r"^def (test_\w+)", open(f"{here}/{f}.py").read(), re.M):
        if not sys.argv[1:] or any(w in f"{f} {name}" for w in sys.argv[1:]):
            jobs.append((f, name))


def one(j):
    r = subprocess.run([sys.executable, f"{here}/{j[0]}.py", j[1]], capture_output=True, text=True)
    return r.returncode, "\n".join(
        l for l in (r.stdout + r.stderr).splitlines() if not re.match(r"\d+ passed", l)
    )


start = time.time()
bad = 0
with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", os.cpu_count() or 2))) as pool:
    for code, text in pool.map(one, jobs):
        bad += code != 0
        print(text, flush=True)
print(f"\n{len(jobs) - bad} passed, {bad} failed, {time.time() - start:.0f} s")
sys.exit(bad > 0)
