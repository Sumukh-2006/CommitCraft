// engine.js: runs the real craft program. Every command gets a fresh copy of the program and of the files, and
// hands the changed files back, so stopping it half way is exactly what a crash leaves behind.
import craft from "./craft.js";

const ROOT = "/repo";
let compiled; // compile once, start many times

async function boot(options) {
  const node = typeof window === "undefined";
  if (!compiled) {
    const url = new URL("./craft.wasm", import.meta.url);
    compiled = node
      ? import("node:fs").then((fs) => WebAssembly.compile(fs.readFileSync(url)))
      : fetch(url).then(async (r) => {
          if (!r.ok) throw new Error(`craft.wasm: HTTP ${r.status}`);
          return WebAssembly.compile(await r.arrayBuffer());
        });
  }
  const wasm = await compiled.catch((e) => {
    compiled = undefined; // so that trying again fetches it again
    throw e;
  });
  return craft({
    ...options,
    instantiateWasm(imports, done) {
      WebAssembly.instantiate(wasm, imports).then((instance) => done(instance, wasm));
      return {};
    },
  });
}

// Files are a Map from path ("a.txt", ".git/HEAD") to {data} for a file, {link} for a link, {dir} for a folder.
function load(FS, files) {
  FS.mkdir(ROOT);
  for (const [path, f] of [...files].sort(([a], [b]) => (a < b ? -1 : 1))) {
    const full = `${ROOT}/${path}`;
    if (f.dir) FS.mkdirTree(full);
    else {
      FS.mkdirTree(full.slice(0, full.lastIndexOf("/")));
      if (f.link !== undefined) FS.symlink(f.link, full);
      else {
        FS.writeFile(full, f.data);
        if (f.mode) FS.chmod(full, f.mode);
      }
    }
  }
}

function save(FS, dir = ROOT, out = new Map()) {
  for (const name of FS.readdir(dir)) {
    if (name === "." || name === "..") continue;
    const full = `${dir}/${name}`;
    const st = FS.lstat(full);
    const path = full.slice(ROOT.length + 1);
    if (FS.isLink(st.mode)) out.set(path, { link: FS.readlink(full) });
    else if (FS.isDir(st.mode)) {
      out.set(path, { dir: true });
      save(FS, full, out);
    } else out.set(path, { data: FS.readFile(full), mode: st.mode & 0o777 });
  }
  return out;
}

// Returns {code, out, err, text, files}. `text` is both outputs in order. Code 99: stopped at a write step.
export async function run(files, args, { env = {}, cwd = "", color = false, stopAt = 0 } = {}) {
  const bytes = { out: [], err: [], text: [] };
  const sink = (k) => (c) => {
    if (c === null) return;
    bytes[k].push(c & 255);
    bytes.text.push(c & 255);
  };
  let code = 0;
  const vars = { HOME: "/home/you", TZ: "UTC", NO_COLOR: "1", ...env };
  if (color) vars.CRAFT_COLOR = "1";
  if (stopAt) vars.CRAFT_CRASH_AT = String(stopAt);
  const m = await boot({
    thisProgram: "craft",
    stdin: () => null,
    stdout: sink("out"),
    stderr: sink("err"),
    onExit: (c) => (code = c),
    preRun: [(m) => Object.assign(m.ENV, vars)], // later is too late: the program copies these as it starts
  });
  load(m.FS, files);
  m.FS.chdir(cwd ? `${ROOT}/${cwd}` : ROOT);
  try {
    const r = m.callMain([...args]);
    if (r) code = r;
  } catch (e) {
    if (e?.name !== "ExitStatus") throw e;
    code = e.status;
  }
  const text = (k) => new TextDecoder().decode(new Uint8Array(bytes[k]));
  return { code, out: text("out"), err: text("err"), text: text("text"), files: save(m.FS) };
}

export async function state(files) {
  const s = { on: "", at: "", merging: "", refs: [], commits: [] };
  if (!files.has(".git/HEAD")) return null;
  const r = await run(files, ["web-state"]);
  if (r.code) return null;
  for (const line of r.out.split("\n")) {
    const [kind, a, b, c, d] = line.split("\t");
    if (kind === "head") Object.assign(s, { on: a, at: b });
    if (kind === "merging") s.merging = a;
    if (kind === "ref") s.refs.push({ name: a, oid: b });
    if (kind === "commit") s.commits.push({ oid: a, tree: b, parents: c ? c.split(" ") : [], subject: d });
  }
  return s;
}

const same = (a, b) =>
  a.link === b.link && !a.dir === !b.dir && a.data?.length === b.data?.length && (a.data ?? []).every((x, i) => x === b.data[i]);

// What one command changed: [{path, kind: "new" | "changed" | "gone"}]
export function changes(before, after) {
  const out = [];
  for (const [path, f] of after)
    if (!f.dir) {
      const old = before.get(path);
      if (!old) out.push({ path, kind: "new" });
      else if (!same(old, f)) out.push({ path, kind: "changed" });
    }
  for (const [path, f] of before) if (!f.dir && !after.has(path)) out.push({ path, kind: "gone" });
  return out.sort((a, b) => (a.path < b.path ? -1 : 1));
}

// Run a command once per write step, stopping it there. The last entry is the finished run.
export async function everyStep(files, args, options) {
  const steps = [];
  for (let n = 1; n < 200; n++) {
    const r = await run(files, args, { ...options, stopAt: n });
    steps.push(r);
    if (r.code !== 99) break;
  }
  return steps;
}

export const text = (s) => ({ data: new TextEncoder().encode(s) });
export const read = (f) => (f?.data ? new TextDecoder().decode(f.data) : "");
