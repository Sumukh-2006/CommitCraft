// shell.js: enough of a shell to use craft: a few file commands, quotes, > and >>, && and ;
import { read, run, text } from "./engine.js";

const ALIAS = { co: "switch", st: "status", ci: "commit", br: "branch" };
export const COMMANDS = "init add rm restore commit reset status diff log show reflog branch switch merge cherry-pick tag gc fsck cat-file ls-tree hash-object rev-parse merge-base".split(" ");
const TOOLS = ["git", "craft", "ls", "cat", "echo", "rm", "mkdir", "touch", "cd", "pwd", "clear", "help"];

export function split(line) { // into [{args, to, append, then}]
  const out = [];
  let args = [];
  let word = null;
  let to = null;
  let expect = false;
  let append = false;
  const end = () => {
    if (word === null) return;
    if (expect) {
      to = word;
      expect = false;
    } else args.push(word);
    word = null;
  };
  const stop = (then) => {
    end();
    if (expect) throw new Error("say which file comes after >");
    if (args.length) out.push({ args, to, append, then });
    args = [];
    to = null;
    append = false;
  };
  for (let i = 0; i < line.length; i++) {
    const c = line[i];
    if (c === "'" || c === '"') {
      const close = line.indexOf(c, i + 1);
      if (close < 0) throw new Error(`a ${c} is missing at the end`);
      word = (word ?? "") + line.slice(i + 1, close);
      i = close;
    } else if (c === "\\" && i + 1 < line.length) word = (word ?? "") + line[++i];
    else if (c === " " || c === "\t") end();
    else if (c === ">") {
      end();
      append = line[i + 1] === ">";
      if (append) i++;
      expect = true;
    } else if (c === ";") stop(";");
    else if (c === "&" && line[i + 1] === "&") {
      stop("&&");
      i++;
    } else if (c === "|" || c === "&") throw new Error(`${c} does not work here`);
    else word = (word ?? "") + c;
  }
  stop(";");
  return out;
}

export class Shell {
  constructor(files, env) {
    this.files = files;
    this.env = env;
    this.cwd = "";
  }

  path(p) {
    const parts = p.startsWith("/") ? [] : this.cwd.split("/").filter(Boolean);
    for (const s of p.split("/")) {
      if (s === "..") parts.pop();
      else if (s && s !== ".") parts.push(s);
    }
    return parts.join("/");
  }

  isDir(p) {
    return !p || !!this.files.get(p)?.dir || [...this.files.keys()].some((k) => k.startsWith(`${p}/`));
  }

  // Why a file or folder cannot be made at this path, or "" if it can.
  blocked(p) {
    if (!p) return "is not a file name";
    const parts = p.split("/");
    if (parts.some((x) => new TextEncoder().encode(x).length > 255)) return "is too long for a file name";
    for (let i = 1; i < parts.length; i++) {
      const f = this.files.get(parts.slice(0, i).join("/"));
      if (f && !f.dir) return `cannot be made, because ${parts.slice(0, i).join("/")} is a file`;
    }
    return "";
  }

  // {code, text, clear}. The files move on only when a command has finished.
  async line(input) {
    let all = "";
    let code = 0;
    let parts;
    try {
      parts = split(input);
    } catch (e) {
      return { code: 2, text: `shell: ${e.message}\n` };
    }
    for (const part of parts) {
      const r = await this.one(part.args, part.to === null);
      code = r.code;
      if (r.clear) return r;
      if (part.to !== null && !code) {
        const p = this.path(part.to);
        if (this.isDir(p)) return { code: 1, text: `${all}shell: ${part.to} is a directory\n` };
        const why = this.blocked(p);
        if (why) return { code: 1, text: `${all}shell: ${part.to || '""'} ${why}\n` };
        this.files.set(p, text((part.append ? read(this.files.get(p)) : "") + r.text));
      } else all += r.text;
      if (code && part.then === "&&") break;
    }
    return { code, text: all };
  }

  async one([name, ...a], color) {
    const no = (t) => ({ code: 1, text: `${name}: ${t}\n` });
    const yes = (t = "") => ({ code: 0, text: t });
    const flags = a.filter((x) => x.startsWith("-"));
    const names = a.filter((x) => !x.startsWith("-"));
    if (name === "git" || name === "craft") return this.craft(a, color);
    if (name === "clear") return { code: 0, text: "", clear: true };
    if (name === "pwd") return yes(`/${this.cwd}\n`);
    if (name === "echo") return yes(`${a.join(" ")}\n`);
    if (name === "help")
      return yes(
        `Git commands   ${COMMANDS.slice(0, 11).join(" ")}\n               ${COMMANDS.slice(11, 21).join(" ")}\n` +
          "Files          ls, cat, rm, mkdir, touch, cd, echo \"text\" > file\nKeys           Tab completes, Up brings back earlier commands\n",
      );
    if (name === "ls") {
      const p = this.path(names[0] ?? "");
      if (!this.isDir(p)) return this.files.has(p) ? yes(`${names[0]}\n`) : no(`there is no ${names[0]}`);
      const pre = p ? `${p}/` : "";
      const seen = new Set();
      for (const [k, f] of this.files) {
        if (!k.startsWith(pre)) continue;
        const [first, ...rest] = k.slice(pre.length).split("/");
        if (first && (flags.some((x) => x.includes("a")) || first[0] !== ".")) seen.add(rest.length || f.dir ? `${first}/` : first);
      }
      return yes(seen.size ? `${[...seen].sort().join("  ")}\n` : "");
    }
    if (name === "cd") {
      const p = this.path(names[0] ?? "/");
      if (!this.isDir(p)) return no(`there is no folder ${names[0]}`);
      this.cwd = p;
      return yes();
    }
    if (["cat", "rm", "mkdir", "touch"].includes(name) && !names.length) return no("say which file");
    let out = "";
    for (const n of names) {
      const p = this.path(n);
      const f = this.files.get(p);
      const why = name === "mkdir" || (name === "touch" && !this.isDir(p)) ? this.blocked(p) : "";
      if (name === "mkdir" && (f || this.isDir(p))) return no(`${n || '""'} is already there`);
      if (why) return no(`${n || '""'} ${why}`);
      if (name === "mkdir") this.files.set(p, { dir: true });
      else if (name === "touch") {
        if (!f && !this.isDir(p)) this.files.set(p, text(""));
      } else if (name === "cat") {
        if (this.isDir(p)) return no(`${n} is a folder`);
        if (!f) return no(`there is no ${n}`);
        if (p.startsWith(".git/objects/") || p === ".git/index") return no(`${n} is not text. For an object, use: git cat-file -p <id>`);
        out += read(f);
      } else {
        if (this.isDir(p)) {
          if (!p) return no("that would remove everything. Use Start over instead.");
          if (!flags.some((x) => /r/i.test(x))) return no(`${n} is a folder. Add -r to remove it.`);
          for (const k of [...this.files.keys()]) if (k === p || k.startsWith(`${p}/`)) if (k) this.files.delete(k);
        } else if (!this.files.delete(p)) return no(`there is no ${n}`);
      }
    }
    return yes(out);
  }

  async craft(args, color) {
    let [cmd, ...rest] = args;
    cmd = ALIAS[cmd] ?? cmd;
    if (cmd === "--version" || cmd === "-v") return { code: 0, text: "craft, a Git-compatible program written in C\n" };
    if (cmd === "checkout") { // the older name that many people still type
      if (rest[0] === "--") [cmd, rest] = ["restore", rest.slice(1)];
      else [cmd, rest] = ["switch", rest.map((x) => (x === "-b" ? "-c" : x))];
    }
    while (this.cwd && !this.isDir(this.cwd)) this.cwd = this.cwd.split("/").slice(0, -1).join("/"); // it was removed
    const cwd = this.cwd;
    const files = new Map(this.files);
    if (cwd && !files.has(cwd)) files.set(cwd, { dir: true });
    const r = await run(files, cmd ? [cmd, ...rest] : [], { env: this.env(), cwd, color });
    this.files = r.files;
    return { code: r.code, text: r.text };
  }

  complete(input, branches) {
    const word = input.match(/[^\s>;&]*$/)[0];
    const before = input.slice(0, input.length - word.length).trim().split(/\s+/).filter(Boolean);
    const tool = before[0] === "git" || before[0] === "craft";
    let pool = !before.length ? TOOLS : tool && before.length === 1 ? COMMANDS : [];
    if (!pool.length) {
      const here = this.cwd ? `${this.cwd}/` : "";
      const files = [...this.files].filter(([k, f]) => !f.dir && k.startsWith(here) && (word.startsWith(".git") || !k.startsWith(".git/"))).map(([k]) => k.slice(here.length));
      pool = tool ? [...branches, ...files] : files;
    }
    const hits = [...new Set(pool)].filter((x) => x.startsWith(word)).sort();
    if (!hits.length) return { input, hits };
    let common = hits[0];
    for (const x of hits) while (!x.startsWith(common)) common = common.slice(0, -1);
    return { input: input.slice(0, input.length - word.length) + common + (hits.length === 1 ? " " : ""), hits };
  }
}
