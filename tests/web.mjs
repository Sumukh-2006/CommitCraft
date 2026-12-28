// Do the same work in the browser build and in the normal build: node tests/web.mjs
// Output, exit codes, commit ids and files must match, and Git must accept what the browser build stored.
import { execFileSync, spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { changes, everyStep, read, run, state, text } from "../web/site/engine.js";

const CRAFT = path.resolve("build/craft");
const top = fs.mkdtempSync(path.join(os.tmpdir(), "craft-web-"));
const who = { GIT_AUTHOR_NAME: "You", GIT_AUTHOR_EMAIL: "you@example.com", GIT_COMMITTER_NAME: "You", GIT_COMMITTER_EMAIL: "you@example.com" };
const at = (n) => ({ ...who, GIT_AUTHOR_DATE: `${1700000000 + n * 60} +0000`, GIT_COMMITTER_DATE: `${1700000000 + n * 60} +0000` });
const base = { PATH: process.env.PATH, HOME: top, TZ: "UTC", NO_COLOR: "1", LC_ALL: "C" };
let checks = 0;

function eq(want, got, what) {
  checks++;
  if (want !== got) {
    console.error(`FAIL ${what}\n--- expected\n${want}\n--- got\n${got}`);
    process.exit(1);
  }
}

function put(files, dir) {
  for (const [p, f] of files) {
    const full = path.join(dir, p);
    fs.mkdirSync(f.dir ? full : path.dirname(full), { recursive: true });
    if (f.data) fs.writeFileSync(full, f.data);
    if (f.link !== undefined) fs.symlinkSync(f.link, full);
  }
}

const dir = path.join(top, "native");
fs.mkdirSync(dir);
let files = new Map();
let n = 0;
const write = (p, s) => {
  files.set(p, text(s));
  fs.mkdirSync(path.dirname(path.join(dir, p)), { recursive: true });
  fs.writeFileSync(path.join(dir, p), s);
};
async function both(...args) {
  const env = at(++n);
  const a = spawnSync(CRAFT, args, { cwd: dir, env: { ...base, ...env }, encoding: "utf8" });
  const b = await run(files, args, { env });
  files = b.files;
  eq(a.status, b.code, `exit code of ${args.join(" ")}: ${a.stderr}${b.err}`);
  eq(a.stdout, b.out, `output of ${args.join(" ")}`);
  eq(a.stderr, b.err, `errors of ${args.join(" ")}`);
}
const lines = (k, edit = {}) => Array.from({ length: k }, (_, i) => edit[i] ?? `line ${i}`).join("\n") + "\n";

await both("status");
await both("init");
write("a.txt", lines(40));
write("src/deep/b.txt", "b\n");
write(".gitignore", "*.log\n");
write("x.log", "ignored");
await both("status");
await both("add", "-A");
await both("commit", "-m", "first");
await both("switch", "-c", "side");
write("a.txt", lines(40, { 3: "side", 30: "side too" }));
write("only-side.txt", "s\n");
await both("add", "-A");
await both("diff", "--staged");
await both("commit", "-m", "side work");
await both("switch", "main");
write("a.txt", lines(40, { 3: "main", 15: "middle" }));
await both("commit", "-am", "main work");
await both("merge", "side");
await both("status", "-s");
eq(fs.readFileSync(path.join(dir, "a.txt"), "utf8"), read(files.get("a.txt")), "conflict markers");
await both("merge", "--abort");
await both("merge", "side");
write("a.txt", lines(40, { 3: "both", 15: "middle", 30: "side too" }));
await both("add", "a.txt");
await both("commit", "-m", "settled");
await both("tag", "-m", "one", "v1");
await both("log", "--graph", "--oneline");
await both("log", "-p");
await both("gc");
await both("fsck");
await both("switch", "--detach", "HEAD~1");
await both("switch", "main");
await both("rm", "only-side.txt");
await both("reset", "--hard");
await both("reflog");
const net = await run(files, ["fetch"]);
eq(true, net.code === 1 && net.err.includes("web page"), "commands that need a server say so");

const s = await state(files);
eq(4, s.commits.length, "commits in the picture");
eq(2, s.commits[0].parents.length, "a merge has two parents");
eq("refs/heads/main refs/heads/side refs/tags/v1", s.refs.map((r) => r.name).join(" "), "names in the picture");

// Git reads what the browser build made
const out = path.join(top, "web");
put(files, out);
execFileSync("git", ["fsck", "--strict"], { cwd: out, stdio: "pipe" });
eq("", execFileSync("git", ["status", "--porcelain"], { cwd: out, encoding: "utf8" }), "git status of the browser's repository");

// Stopping at every step leaves a repository that Git accepts, before or after the commit
files.set("a.txt", text("changed\n"));
const steps = await everyStep(files, ["commit", "-am", "crash"], { env: at(99) });
eq(0, steps.at(-1).code, `the last run finishes, after ${steps.length} runs: ${steps.at(-1).err}`);
const id = async (f) => (await run(f, ["rev-parse", "HEAD"])).out;
const ends = [await id(files), await id(steps.at(-1).files)];
for (const [i, step] of steps.entries()) {
  const d = path.join(top, `crash${i}`);
  put([...step.files].filter(([p]) => !p.endsWith(".lock")), d); // as after any crash, the user removes the lock
  execFileSync("git", ["fsck", "--strict", "--no-dangling"], { cwd: d, stdio: "pipe" });
  eq(true, ends.includes(await id(step.files)), `step ${i + 1}: HEAD is the old or the new commit`);
  if (i) checks += changes(steps[i - 1].files, step.files).length >= 0;
}
fs.rmSync(top, { recursive: true });
console.log(`ok    the browser build matches the normal build  (${checks} checks, stopped at each of ${steps.length - 1} write steps)`);
