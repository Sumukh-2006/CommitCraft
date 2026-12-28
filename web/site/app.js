// app.js: the story. One pizza order is committed, looked into, interrupted, argued over and checked.
import { changes, everyStep, read, run, state, text } from "./engine.js";
import { Spring, calm, field, glass, kinetic, magnetic, move } from "./fx.js";
import { graph } from "./graph.js";
import { Shell } from "./shell.js";
import { tour } from "./tour.js";
import { zip } from "./zip.js";

const $ = (s, from = document) => from.querySelector(s);
const $$ = (s, from = document) => [...from.querySelectorAll(s)];
const el = (tag, props = {}, ...kids) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...kids);
  return e;
};
const wait = (ms) => new Promise((r) => setTimeout(r, calm.matches ? 0 : ms));
const env = (when = Date.now()) => {
  const d = `${Math.floor(when / 1000)} +0000`;
  return { GIT_AUTHOR_NAME: "You", GIT_AUTHOR_EMAIL: "you@example.com", GIT_COMMITTER_NAME: "You", GIT_COMMITTER_EMAIL: "you@example.com", GIT_AUTHOR_DATE: d, GIT_COMMITTER_DATE: d };
};
async function must(files, ...args) {
  const r = await run(files, args, { env: env() });
  if (r.code) throw new Error(`craft ${args.join(" ")}: ${r.err}`);
  return r;
}
const short = (s) => s.trim().slice(0, 7);

// ---- look and feel
const water = field($("#field"));
const heads = new Map($$(".kinetic").map((h) => [h, kinetic(h)]));
$$("[data-magnet]").forEach((b) => magnetic(b));
glass($("nav"), { depth: 14, strength: 40 });
glass($("#order"), { depth: 24, strength: 64, blur: 3 });
glass($(".cable"), { depth: 24, strength: 64, blur: 3 });
heads.get($("h1")).wave();

const links = $$("nav a");
const drop = $(".drop");
const dx = new Spring(0, 210, 17);
const dw = new Spring(60, 210, 20);
const slide = (dt) => {
  const a = dx.step(dt);
  const b = dw.step(dt);
  const stretch = Math.min(Math.abs(dx.speed) / 26, 34); // it stretches as it runs, like a drop
  drop.style.width = `${dw.value + stretch}px`;
  drop.style.transform = `translateX(${dx.value - (dx.speed < 0 ? 0 : stretch)}px)`;
  return a || b;
};
let chapter = "";
function place() {
  const middle = innerHeight * 0.45;
  const here = $$("[data-chapter]").findLast((s) => s.getBoundingClientRect().top <= middle) ?? $("#commit");
  if (here.id !== chapter) {
    const first = !chapter;
    chapter = here.id;
    water.scene(chapter);
    links.forEach((a) => (a.hash === `#${chapter}` ? a.setAttribute("aria-current", "true") : a.removeAttribute("aria-current")));
    if (!first && chapter !== "inside" && chapter !== "commit") heads.get($("h2", here))?.wave(-0.9);
  }
  const a = $("nav a[aria-current]");
  dx.target = a.offsetLeft;
  dw.target = a.offsetWidth;
  if (calm.matches || !dx.value) Object.assign(dx, { value: dx.target, speed: 0 }), (dw.value = dw.target);
  move(slide);
  scrolly();
  arrows();
  if (chapter !== "crash" && recovered && !plug.disabled && document.body.classList.contains("dark")) restore(); // never leave the lights off
}

// The arrows: one press is one stop, the same from the keyboard and from the buttons.
let aim = null; // where a jump is heading, so quick presses add up
let aimed = 0;
const settled = () => (aim = null);
function stops() {
  const phone = innerWidth <= 800;
  const top = (e) => e.getBoundingClientRect().top + scrollY;
  const end = document.documentElement.scrollHeight - innerHeight;
  return $$("[data-chapter]").flatMap((s) =>
    s.id === "inside"
      ? $$(".steps article", s).map((a) => ({ name: $("h2", a).getAttribute("aria-label") ?? $("h2", a).textContent, y: top(a) - (phone ? innerHeight * 0.6 : (innerHeight - a.offsetHeight) / 2) }))
      : [{ name: $("a[href='#" + s.id + "']", $("nav")).textContent, y: top(s) }],
  ).map((s) => ({ ...s, y: Math.round(Math.max(0, Math.min(end, s.y))) }));
}
const beside = (way) => {
  const from = aim ?? scrollY;
  const all = stops();
  return way > 0 ? all.find((s) => s.y > from + 8) : all.findLast((s) => s.y < from - 8);
};
function jump(way) {
  const to = beside(way);
  if (!to) return;
  aim = to.y;
  clearTimeout(aimed);
  aimed = setTimeout(settled, 1500);
  scrollTo({ top: to.y });
  arrows();
  const b = way > 0 ? $("#next") : $("#prev");
  b.classList.add("hit");
  setTimeout(() => b.classList.remove("hit"), 180);
}
function arrows() {
  for (const [id, way, word] of [["#prev", -1, "Back"], ["#next", 1, "Next"]]) {
    const to = beside(way);
    const b = $(id);
    b.title = to ? `${word}: ${to.name}` : way > 0 ? "This is the last stop" : "This is the first stop";
    b.setAttribute("aria-label", b.title);
    b.setAttribute("aria-disabled", String(!to));
  }
}
$("#prev").addEventListener("click", () => jump(-1));
$("#next").addEventListener("click", () => jump(1));
addEventListener("scrollend", () => (settled(), arrows()));
addEventListener("wheel", settled, { passive: true });
addEventListener("touchstart", settled, { passive: true });
addEventListener("keydown", (e) => {
  const way = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
  if (!way || e.defaultPrevented || e.altKey || e.ctrlKey || e.metaKey || e.shiftKey) return;
  if (e.target.closest("input, textarea")) return; // there the arrows move the cursor or the slider
  e.preventDefault();
  if (!e.repeat) jump(way);
});

addEventListener("scroll", place, { passive: true });
addEventListener("resize", place);

// ---- 1. commit
const START = [["order.txt", "1 margherita\n"], ["sides.txt", "garlic bread\n"]];
let story; // the repository after the first commit
let commits = 0;

async function firstCommit(message) {
  let files = new Map(START.map(([p, s]) => [p, text(s)]));
  files = (await must(files, "init")).files;
  files = (await must(files, "add", "-A")).files;
  files = (await must(files, "commit", "-m", message)).files;
  story = files;
  const id = (await must(files, "rev-parse", "HEAD")).out.trim();
  await Promise.all([buildSlabs(id), buildCrash(), buildBytes(id)]);
  return id;
}

$("#order").addEventListener("submit", async (e) => {
  e.preventDefault();
  const button = $("#order button");
  button.disabled = true;
  try {
    const message = $("#message").value.trim() || "Order a margherita";
    const id = await inTurn(() => (shell ? firstCommit(message) : begin(message)));
    const b = button.getBoundingClientRect();
    commits++;
    water.grow(4 + commits);
    water.burst(b.left + b.width / 2, b.top + b.height / 2);
    water.wave(b.left + b.width / 2, b.top + b.height / 2);
    heads.get($("h1")).wave(0.9);
    $("#receipt").replaceChildren("Saved as ", el("b", { textContent: id }), ". Your order is now a commit. Scroll down to look inside it.");
    if (!touched) await inTurn(startPlay);
  } catch (err) {
    $("#receipt").textContent = shell ? `That did not work. ${err.message}` : NO_START;
  }
  button.disabled = false;
});

// ---- 2. inside
const slabs = $(".slabs");
const articles = $$(".steps article");
let shown = -1;
const lift = new Spring(0, 120, 19); // keeps the visible part of the stack in the middle

async function buildSlabs(id) {
  const [tree, commit, blob] = await Promise.all([must(story, "ls-tree", "HEAD"), must(story, "cat-file", "-p", id), must(story, "rev-parse", "HEAD:order.txt")]);
  const b = blob.out.trim();
  const t = commit.out.match(/^tree (\w+)/)[1];
  const pre = (s) => { // colour every name that belongs to a slab
    const p = el("pre");
    for (const part of s.trim().split(/(\b[0-9a-f]{40}\b)/)) {
      const kind = part === b ? "blob" : part === t ? "tree" : part === id ? "commit" : "";
      p.append(/^[0-9a-f]{40}$/.test(part) ? el("span", { className: kind ? `c-${kind}` : "", textContent: part.slice(0, 10) }) : part);
    }
    return p;
  };
  const slab = (title, kind, name, body, hue) => {
    const s = el("div", { className: "slab" }, el("h3", {}, title, el("span", { className: `id ${kind ? `c-${kind}` : ""}`, textContent: name })), pre(body));
    s.style.setProperty("--hue", hue);
    return s;
  };
  slabs.replaceChildren(
    slab("order.txt", "blob", b.slice(0, 10), read(story.get("order.txt")), "var(--gold)"),
    slab("The folder", "tree", t.slice(0, 10), tree.out.replace(/^\d+ blob (\w+)\t(.*)$/gm, "$1  $2"), "var(--gold)"),
    slab("Your commit", "commit", id.slice(0, 10), commit.out.replace(/ <[^>]*> \d+ .*$/gm, "").replace(/\n+/g, "\n"), "var(--mint)"),
    slab("The branch main", "", ".git/refs/heads/main", id, "#fff"),
  );
  shown = -1;
  scrolly();
}

const raise = (dt) => {
  const busy = lift.step(dt);
  slabs.style.transform = `translateY(${lift.value}px)`;
  return busy;
};
function scrolly() {
  const box = $("#inside").getBoundingClientRect();
  if (box.top > innerHeight || box.bottom < 0) return;
  const line = innerWidth < 800 ? innerHeight * 0.72 : innerHeight * 0.55;
  const now = Math.max(0, articles.findLastIndex((a) => a.getBoundingClientRect().top < line - (innerWidth < 800 ? 0 : innerHeight * 0.1)));
  if (now === shown) return;
  shown = now;
  articles.forEach((a, i) => a.classList.toggle("now", i === now));
  [...slabs.children].forEach((s, i) => {
    const show = i <= now;
    if (show && !s.classList.contains("in") && !calm.matches) {
      const y = new Spring(-46, 150, 15);
      y.target = 0;
      move((dt) => {
        const busy = y.step(dt);
        s.style.transform = busy ? `translateY(${y.value}px) scale(${1 - Math.abs(y.value) / 900})` : "";
        return busy;
      });
    }
    s.classList.toggle("in", show);
  });
  const all = [...slabs.children];
  if (!all.length) return;
  lift.target = (all[now].offsetTop - all.at(-1).offsetTop) / -2;
  if (calm.matches) lift.value = lift.target;
  move(raise);
}

// ---- 3. crash
let steps = [];
let before; // the files just before the commit that gets interrupted
let oldId = "";
let recovered = null;
let pull = 0; // counts plug pulls, so an old one cannot finish into a new one
const CRASH = ["commit", "-am", "Add two lemonades"];
const moment = $("#moment");

async function buildCrash() {
  if (document.body.classList.contains("dark")) lights();
  pull++;
  before = new Map(story).set("sides.txt", text("garlic bread\n2 lemonades\n"));
  oldId = (await must(before, "rev-parse", "HEAD")).out.trim();
  steps = await everyStep(before, CRASH, { env: env() });
  moment.max = steps.length - 1;
  recovered = null;
  plug.disabled = moment.disabled = false;
  showStep();
}

const TELL = [
  [(f) => f.moved, "The branch has moved", "main now names the new commit. From here on, the commit has happened."],
  [(f) => f.lockMain, "Moving the branch", "The new address for main is written beside the old one. A single rename swaps them."],
  [(f) => f.named === 3 && f.index, "The list is saved", "The staging list now matches. main has not moved yet, so the old order still stands."],
  [(f) => f.named > 0, "Giving things their names", "Only finished, flushed files get their real names, so a half-written one can never pass for a real one."],
  [(f) => f.temp > 0, "Writing the new contents", "The file, the folder and the commit are written under temporary names. Nothing points at them."],
  [() => true, "Getting ready", "CommitCraft takes a lock, so no other command can write at the same time."],
];

function facts(files) {
  const diff = changes(before, files).filter((c) => c.path.startsWith(".git/"));
  const fresh = (re) => diff.filter((c) => c.kind === "new" && re.test(c.path));
  return {
    diff,
    temp: fresh(/tmp_obj/).length,
    named: fresh(/objects\/[0-9a-f]{2}\//).length,
    lockMain: files.has(".git/refs/heads/main.lock"),
    index: !files.has(".git/index.lock"),
    moved: read(files.get(".git/refs/heads/main")).trim() !== oldId,
  };
}

function showStep() {
  if (!steps.length) return;
  const n = Number(moment.value);
  const files = steps[n - 1].files;
  const f = facts(files);
  const prior = n > 1 ? new Set(facts(steps[n - 2].files).diff.map((c) => c.path)) : new Set();
  const [, title, body] = TELL.find(([is]) => is(f));
  $("#stepno").textContent = `${n} of ${steps.length - 1}`;
  moment.style.setProperty("--at", `${((n - 1) / (steps.length - 2)) * 100}%`);
  moment.setAttribute("aria-valuetext", `Step ${n}: ${title}`);
  $("#stage-name").replaceChildren(el("strong", { textContent: title }), body);
  const rows = f.diff
    .filter((c) => !(c.path === ".git/index" && !f.index))
    .map(({ path, kind }) => {
      const p = path.slice(5);
      const half = /tmp_obj|\.lock$/.test(p);
      const what = /tmp_obj/.test(p) ? "temporary, nothing uses it" : p === "index.lock" ? "lock, only one writer" : p.endsWith(".lock") ? "new address, not in use yet" : p.startsWith("objects/") ? "stored and safe" : p === "index" ? "staging list updated" : p.startsWith("logs/") ? "history note" : "main moved";
      const li = el("li", { className: `${half ? "half" : "done"} ${prior.has(path) ? "" : "fresh"}` }, el("span", { textContent: p.replace(/([0-9a-f]{2}\/[0-9a-f]{5})[0-9a-f]{33}/, "$1…") }), el("span", { textContent: what }));
      return kind === "gone" ? "" : li;
    });
  $("#disk").replaceChildren(...(rows.length ? rows : [el("li", {}, "Nothing has been written yet.")]));
  if (!document.body.classList.contains("dark")) $("#verdict").replaceChildren();
}
moment.addEventListener("input", showStep);

const plug = $("#plug");
plug.addEventListener("click", async () => {
  if (document.body.classList.contains("dark")) return restore();
  if (!steps.length) return;
  const mine = ++pull;
  const n = Number(moment.value);
  const left = new Map(steps[n - 1].files);
  document.body.classList.add("dark");
  water.power(false);
  heads.get($("#crash h2")).fall(true);
  moment.disabled = plug.disabled = true;
  for (const p of [...left.keys()]) if (p.endsWith(".lock")) left.delete(p); // what craft tells you to do after a crash
  const [check, now, count] = await Promise.all([run(left, ["fsck"]), must(left, "rev-parse", "HEAD"), run(left, ["log", "--oneline"])]);
  await wait(900);
  if (mine !== pull) return;
  recovered = left;
  const id = now.out.trim();
  const whole = check.code === 0 && (id === oldId || count.out.trim().split("\n").length === 2);
  $("#verdict").replaceChildren(
    el("p", {}, `Stopped dead at step ${n}. CommitCraft checks what is left:`),
    el("p", { className: whole ? "good" : "bad", textContent: (check.out || check.err).trim() }),
    el("p", {}, id === oldId ? `main is still at ${short(id)}, the old order. Nothing was lost.` : `main is at ${short(id)}. The commit made it in time.`),
  );
  plug.textContent = "Turn the power back on";
  plug.disabled = false;
  if (chapter !== "crash") restore();
});

function lights() {
  document.body.classList.remove("dark");
  water.power(true);
  heads.get($("#crash h2")).fall(false);
  plug.textContent = "Pull the plug";
  plug.disabled = moment.disabled = false;
}

async function restore() {
  const mine = pull;
  plug.disabled = true;
  let line = "The commit had already finished, so there is nothing to repeat.";
  if ((await must(recovered, "rev-parse", "HEAD")).out.trim() === oldId) {
    const again = await run(recovered, CRASH, { env: env() });
    line = again.code ? again.err : `Ran the same commit again: ${again.out.trim()}`;
  }
  if (mine !== pull) return;
  lights();
  const b = plug.getBoundingClientRect();
  water.wave(b.left + b.width / 2, b.top + b.height / 2);
  $("#verdict").replaceChildren(el("p", { className: "good", textContent: line }), el("p", { textContent: "Try another moment. Every one of them ends well." }));
}

// ---- 4. play
const log = $("#log");
const cmd = $("#cmd");
const editor = $("#editor");
const draw = graph($("#tree"), (oid) => submit(`git show ${oid.slice(0, 7)}`));
let shell;
let now = null; // what the tree shows
let touched = false; // has the visitor used the terminal?
let base;
let undo = [];
let open = "order.txt";
let step = 0;
let queue = Promise.resolve();
let unsaved = 0; // edits waiting for a running command to finish
const inTurn = (job) => { // one thing at a time, in the order it was asked for
  const p = queue.then(job);
  queue = p.catch(() => {});
  return p;
};
let past = [];
let back = 0;
let draft = ""; // what was being typed before looking back

async function startPlay() {
  let files = new Map(story).set("sides.txt", text("garlic bread\n2 lemonades\n"));
  files = (await must(files, ...CRASH)).files;
  base = files;
  await reset();
}

async function reset() {
  shell = new Shell(new Map(base), env);
  undo = [];
  step = 0;
  open = "order.txt";
  log.replaceChildren(el("div", { className: "a90", textContent: "This is your pizza order, with both commits. Type help to see what works here.\n" }));
  await refresh();
  $("#delta").replaceChildren(el("li", {}, "Run a command, and every file it touches shows up here."));
}

const LONG = 20000;
function paint(s) { // terminal colours
  const out = document.createDocumentFragment();
  let cls = "";
  for (const part of s.split(/(\x1b\[\d*m)/)) {
    const code = part.match(/^\x1b\[(\d*)m$/);
    if (code) cls = code[1] && code[1] !== "0" ? `a${code[1]}` : "";
    else if (part) out.append(cls ? el("span", { className: cls, textContent: part }) : part);
  }
  return out;
}

const submit = (line) => (queue = queue.then(() => execute(line)).catch((e) => log.append(el("div", { className: "a31", textContent: `The page hit a problem: ${e.message}\n` }))));

async function execute(line) {
  if (!line.trim()) return;
  if (!shell) return void log.append(el("div", { className: "a31", textContent: "The program has not started yet.\n" }));
  touched = true;
  past.push(line);
  back = past.length;
  log.append(el("div", { className: "in", textContent: line }));
  const old = new Map(shell.files);
  const r = await shell.line(line).catch((e) => {
    shell.files = old; // whatever went wrong, the repository stays as it was
    throw e;
  });
  if (r.text.length > LONG) r.text = `${r.text.slice(0, LONG)}\n(Too long to show. ${r.text.length - LONG} more characters.)\n`;
  if (r.clear) log.replaceChildren();
  else log.append(el("div", {}, paint(r.text)));
  while (log.childNodes.length > 400) log.firstChild.remove();
  if (changes(old, shell.files).length) undo = [...undo.slice(-40), old];
  await refresh(line);
  await showDelta(old);
  $("#term").scrollTop = 1e9;
  return r;
}

async function refresh(line = "") {
  now = (await state(shell.files)) ?? { on: "", at: "", merging: "", refs: [], commits: [] };
  draw(now);
  tabs();
  guide(line);
  $("[data-act=undo]").disabled = !undo.length;
}

async function showDelta(old) {
  const all = changes(old, shell.files);
  const items = [];
  const seen = all.filter((c) => /objects\/[0-9a-f]{2}\//.test(c.path) && c.kind === "new").slice(0, 14);
  const kinds = await Promise.all(seen.map((c) => run(shell.files, ["cat-file", "-t", c.path.slice(13).replace("/", "")])));
  const NAMES = { blob: "New file contents stored", tree: "New folder list stored", commit: "New commit stored", tag: "New tag stored" };
  seen.forEach((c, i) => items.push([NAMES[kinds[i].out.trim()] ?? "New object stored", `objects/${c.path.slice(13, 21)}…`, i]));
  let gone = 0;
  for (const c of all) {
    const p = c.path.slice(5);
    const name = p.replace(/^refs\/(heads|tags)\//, "");
    if (!c.path.startsWith(".git/")) items.push([`${c.path} ${c.kind === "new" ? "appeared" : c.kind === "gone" ? "was removed" : "changed"} in your folder`, c.path]);
    else if (p.startsWith("refs/heads/")) items.push([c.kind === "new" ? `Branch ${name} was made` : c.kind === "gone" ? `Branch ${name} was removed` : `Branch ${name} moved`, p]);
    else if (p.startsWith("refs/tags/")) items.push([`Tag ${name} was ${c.kind === "gone" ? "removed" : "made"}`, p]);
    else if (p === "HEAD") items.push(["You are somewhere else now", p]);
    else if (p === "MERGE_HEAD") items.push([c.kind === "gone" ? "The merge is over" : "A merge is waiting for you", p]);
    else if (p.endsWith(".pack")) items.push(["Many objects were packed into one file", `${p.slice(0, 23)}…`]);
    else if (p.startsWith("objects/") && c.kind === "gone") gone++;
  }
  if (gone) items.push([`${gone} single files were removed after packing`, "objects/"]);
  const index = all.some((c) => c.path === ".git/index");
  if (index && items.length) items.push(["Staging list updated", "index"]);
  $("#delta").replaceChildren(...(items.length ? items.map(([a, b]) => el("li", {}, a, el("code", { textContent: b }))) : [el("li", {}, "That command only looked. It changed nothing.")]));
}

function tabs() {
  const names = [...shell.files].filter(([p, f]) => f.data && !p.startsWith(".git/")).map(([p]) => p).sort();
  if (!names.includes(open)) open = names[0] ?? "";
  $("#tabs").replaceChildren(
    ...names.map((p) => {
      const b = el("button", { type: "button", textContent: p, onclick: () => ((open = p), tabs()) });
      b.setAttribute("aria-pressed", p === open);
      return b;
    }),
  );
  const v = open ? read(shell.files.get(open)) : "";
  if (!unsaved && editor.value !== v) editor.value = v;
  editor.disabled = !open;
}
editor.addEventListener("input", () => {
  touched = true;
  const [path, data] = [open, text(editor.value)];
  unsaved++;
  inTurn(() => {
    unsaved--;
    if (shell.files.get(path)?.data) shell.files.set(path, { ...shell.files.get(path), ...data });
  });
});

$("#prompt").addEventListener("submit", (e) => {
  e.preventDefault();
  const line = cmd.value;
  cmd.value = "";
  submit(line);
});
cmd.addEventListener("keydown", (e) => {
  if (e.key === "ArrowUp" || e.key === "ArrowDown") {
    e.preventDefault();
    if (typing) return;
    if (back === past.length) draft = cmd.value;
    back = Math.min(past.length, Math.max(0, back + (e.key === "ArrowUp" ? -1 : 1)));
    cmd.value = back === past.length ? draft : past[back];
    cmd.setSelectionRange(cmd.value.length, cmd.value.length);
  } else if (e.key === "Tab" && !e.shiftKey && cmd.value) {
    e.preventDefault();
    const names = now.refs.map((r) => r.name.replace(/^refs\/(heads|tags)\//, ""));
    const r = shell.complete(cmd.value, names);
    if (r.input === cmd.value && r.hits.length > 1) {
      log.append(el("div", { className: "a90", textContent: `${r.hits.join("  ")}\n` }));
      $("#term").scrollTop = 1e9;
    }
    cmd.value = r.input;
  }
});
$("#tree").addEventListener("keydown", (e) => {
  const way = { ArrowDown: 1, ArrowUp: -1 }[e.key];
  if (!way) return;
  e.preventDefault();
  const all = $$("#tree .commit").sort((a, b) => a.getBoundingClientRect().top - b.getBoundingClientRect().top);
  all[all.indexOf(e.target.closest(".commit")) + way]?.focus();
});
$("#term").addEventListener("click", () => String(getSelection()) || cmd.focus({ preventScroll: true }));

let typing = false;
async function type(lines) { // run commands as if the visitor typed them
  if (typing) return;
  typing = true;
  guide();
  for (const line of lines) {
    for (let i = 1; i <= line.length && !calm.matches; i += 2) {
      cmd.value = line.slice(0, i);
      await wait(11);
    }
    cmd.value = line;
    await wait(170);
    cmd.value = "";
    await submit(line);
    await wait(260);
  }
  typing = false;
  guide();
}

const tip = (name) => now.refs.find((r) => r.name === `refs/heads/${name}`)?.oid;
function reaches(from, to) { // is commit `to` part of the history of `from`?
  const todo = [from];
  const seen = new Set();
  while (todo.length) {
    const c = todo.pop();
    if (c === to) return true;
    if (seen.has(c)) continue;
    seen.add(c);
    todo.push(...(now.commits.find((x) => x.oid === c)?.parents ?? []));
  }
  return false;
}
const settle = (say, line) => ({ say, run: [`echo "${line}" > order.txt`, "git add order.txt", 'git commit -m "Settle the toppings"'] });
const GUIDE = [
  { title: "Make a branch", about: "A branch lets a friend try something without touching your order.", go: [{ say: "Make the branch", run: ["git switch -c pineapple"] }], done: () => !!tip("pineapple") },
  { title: "Add pineapple", about: "On the branch, the friend changes the pizza and commits.", go: [{ say: "Add pineapple", run: ['echo "1 margherita with pineapple" > order.txt', 'git commit -am "Add pineapple"'] }], done: () => tip("pineapple") && tip("pineapple") !== tip("main") },
  { title: "Add olives on main", about: "Meanwhile you go back to main and change the same line.", go: [{ say: "Add olives", run: ["git switch main", 'echo "1 margherita with olives" > order.txt', 'git commit -am "Add olives"'] }], done: () => tip("main") && tip("pineapple") && !reaches(tip("pineapple"), tip("main")) },
  { title: "Merge the two", about: "Both of you changed the same line, so CommitCraft stops and asks a person.", go: [{ say: "Merge pineapple", run: ["git merge pineapple"] }], done: () => !!now.merging || now.commits.some((c) => c.parents.length > 1) },
  { title: "Settle it", about: "order.txt shows both versions. Pick one here, or edit the file and commit it yourself.", go: [settle("Olives", "1 margherita with olives"), settle("Pineapple", "1 margherita with pineapple"), settle("Both", "1 margherita with olives and pineapple")], done: () => now.commits.some((c) => c.parents.length > 1) },
  { title: "See the history", about: "Two lines of work, joined again. Click any bead in the tree to see what it changed.", go: [{ say: "Draw the history", run: ["git log --graph --oneline"] }], done: (line) => /log\b.*--graph/.test(line) },
];

function guide(line = "") {
  while (step < GUIDE.length && GUIDE[step].done(line)) step++;
  const cards = GUIDE.map((g, i) => {
    const li = el("li", { className: i < step ? "done" : i === step ? "now" : "" }, el("h3", { textContent: g.title }));
    if (i < step) li.append("Done");
    if (i === step) {
      li.setAttribute("aria-current", "step");
      li.append(el("p", { textContent: g.about }), el("div", { className: "choices" }, ...g.go.map((o) => el("button", { type: "button", textContent: o.say, disabled: typing, onclick: () => type(o.run) }))));
    }
    return li;
  });
  if (step === GUIDE.length) {
    const end = el("li", { className: "now" }, el("h3", { textContent: "That is the whole order" }), el("p", { textContent: "You branched, clashed and merged. It is a real repository, so you can take it home and open it with Git." }));
    end.append(el("div", { className: "choices" }, el("button", { type: "button", textContent: "Download it", onclick: acts.zip }), el("button", { type: "button", textContent: "Start over", onclick: acts.reset })));
    cards.push(end);
  }
  $("#guide").replaceChildren(...cards);
}

const acts = {
  undo: () => {
    inTurn(async () => {
      if (!undo.length) return;
      shell.files = undo.pop();
      step = 0;
      log.append(el("div", { className: "a90", textContent: "Went back one command.\n" }));
      await refresh();
    });
  },
  reset: () => inTurn(reset),
  zip: () => {
    const a = el("a", { href: URL.createObjectURL(zip(shell.files, "pizza-order")), download: "pizza-order.zip" });
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);
  },
};
$$("[data-act]").forEach((b) => b.addEventListener("click", () => shell && !typing && acts[b.dataset.act]()));
$$("[data-big]").forEach((b) =>
  b.addEventListener("click", () => {
    const p = b.closest(".panel");
    const set = () => {
      const big = !p.classList.contains("big");
      $$("#play .panel").forEach((x) => {
        x.classList.toggle("big", x === p && big);
        $("[data-big]", x).textContent = x === p && big ? "Shrink" : "Expand";
      });
    };
    $$("#play .panel").forEach((x) => (x.style.viewTransitionName = x.dataset.panel));
    if (document.startViewTransition && !calm.matches) {
      const t = document.startViewTransition(set);
      t.ready.catch(() => {}); // a quick second click skips the first animation
      const clear = () => $$("#play .panel").forEach((x) => (x.style.viewTransitionName = ""));
      t.finished.then(clear, clear);
    }
    else set();
  }),
);

// ---- 5. proof
const hashme = $("#hashme");
let turn = 0;
async function rename() {
  const mine = ++turn;
  const r = await run(new Map([["x", text(hashme.value)]]), ["hash-object", "x"]);
  if (mine !== turn) return;
  $("#hash").textContent = r.out.trim();
  $("#hashcmd").textContent = `printf '%s' '${hashme.value.replaceAll("'", "'\\''")}' | git hash-object --stdin`;
}
hashme.addEventListener("input", rename);

let flips = 0;
async function buildBytes(id) {
  flips++;
  const path = `.git/objects/${id.slice(0, 2)}/${id.slice(2)}`;
  const good = story.get(path).data;
  const files = story;
  $("#flipped").className = "result";
  $("#flipped").textContent = "The repository is healthy.";
  $("#bytes").replaceChildren(
    ...[...good].map((x, i) => {
      const b = el("button", { type: "button", textContent: x.toString(16).padStart(2, "0") });
      b.setAttribute("aria-label", `Damage byte ${i + 1}`);
      b.onclick = async () => {
        const hurt = b.classList.contains("hurt");
        $$("#bytes .hurt").forEach((o) => {
          o.classList.remove("hurt");
          o.textContent = o.dataset.was;
        });
        const data = Uint8Array.from(good);
        if (!hurt) {
          data[i] ^= 1;
          b.dataset.was = b.textContent;
          b.textContent = data[i].toString(16).padStart(2, "0");
          b.classList.add("hurt");
        }
        const mine = ++flips;
        const r = await run(new Map(files).set(path, { data }), ["fsck"]);
        if (mine !== flips) return;
        $("#flipped").className = `result ${r.code ? "bad" : "good"}`;
        $("#flipped").textContent = r.code ? `Caught it. ${r.err.trim()}` : `Healthy again. ${r.out.trim()}`;
      };
      return b;
    }),
  );
}

async function crumbs() {
  let files = base;
  for (let i = 1; i <= 6; i++) {
    files = new Map(files).set("order.txt", text(`${i + 1} margheritas\n`));
    files = (await must(files, "commit", "-am", `Make it ${i + 1}`)).files;
  }
  const count = (f) => [...f].filter(([p, x]) => x.data && p.startsWith(".git/objects/")).length;
  const n = count(files);
  const show = () => {
    $("#crumbs").className = "crumbs";
    $("#crumbs").replaceChildren(...Array.from({ length: n }, () => el("i")));
    $("#packed").textContent = `Eight commits made ${n} separate files.`;
    $("#gc").textContent = "Pack the objects";
  };
  show();
  $("#gc").onclick = async () => {
    if ($("#crumbs").classList.contains("tight")) return show();
    const r = await run(files, ["gc"]);
    const box = $("#crumbs");
    const dots = [...box.children];
    const to = dots.map((d) => `translate(${box.clientWidth / 2 - d.offsetLeft - d.offsetWidth / 2}px, ${box.clientHeight / 2 - d.offsetTop - d.offsetHeight / 2}px) scale(3.4)`);
    box.classList.add("tight");
    dots.forEach((d, i) => ((d.style.transform = to[i]), (d.style.transitionDelay = `${i * 12}ms`)));
    $("#packed").textContent = `${r.out.trim()}. ${n} files became ${count(r.files)}.`;
    $("#gc").textContent = "Unpack and try again";
  };
}

$$("[data-copy]").forEach((b) =>
  b.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText($(`#${b.dataset.copy}`).textContent);
      b.textContent = "Copied";
    } catch {
      b.textContent = "Select it instead";
    }
    setTimeout(() => (b.textContent = "Copy"), 1600);
  }),
);

// ---- the tour
const dark = () => document.body.classList.contains("dark");
const until = async (ok) => {
  for (let i = 0; i < 200 && !ok(); i++) await new Promise((r) => setTimeout(r, 50));
};
const guided = tour([
  {
    target: "#order",
    title: "Start by saving something",
    text: () => (commits ? "Saved. The long code below the box is the real name of your commit. Git would give it the same one." : "A commit is a saved copy of your files with a note attached. Write a note and press Commit, or let me do it."),
    act: { say: () => (shell && !commits ? "Commit it for me" : ""), run: () => ($("#order").requestSubmit(), until(() => commits)) },
  },
  { target: ".slabs", y: () => stops()[4].y, title: "What a commit is made of", text: "Read from the bottom up. The folder names the file, the commit names the folder, and main names the commit. Matching colours are the same name." },
  {
    target: () => (innerWidth > 800 ? ".crash" : ".cable"), // a phone has no room for both halves
    title: "Stop it half way",
    text: () => (dark() ? "The program stopped dead, and the check says the order is safe. Turn the power back on to finish the job." : "The slider picks a moment during a commit. Pull the plug there and see what is left on the disk."),
    act: { say: () => (!shell ? "" : dark() ? "Turn the power back on" : "Pull the plug for me"), run: () => { const was = dark(); plug.click(); return until(() => dark() !== was && !plug.disabled); } },
  },
  {
    target: "#guide",
    title: "Six steps to a merge",
    text: () => (step < GUIDE.length ? "The white card is always the next step. Its button types the commands into the terminal below." : "All six are done. You made two lines of work and joined them."),
    act: { say: () => (shell && step < GUIDE.length ? "Do this step for me" : ""), run: () => { $("#guide li.now button").click(); return until(() => !typing); } },
  },
  { target: ".term", title: "A terminal that works", text: "Type Git commands here. Up and Down bring back earlier ones, Tab finishes a name, and Undo takes back the last change.", act: { say: () => (shell ? "Run git status" : ""), run: () => submit("git status") } },
  { target: ".tree", title: "The shape of your history", text: "Each bead is a commit, newest at the top. A second colour is a second line of work. Click a bead to see what it changed." },
  { target: ".files", title: "Your files", text: "Edit a file here as you would in any editor. Then commit it in the terminal." },
  { target: ".git", title: "Behind the scenes", text: "After every command, this lists what changed inside .git. You can also download the whole repository and open it with Git." },
  { target: ".same", title: "Check it yourself", text: "Type anything and see the name Git gives it. Copy the command to compare with Git on your own computer." },
  { target: ".get", title: "That is the tour", text: "Read the code, or install CommitCraft and use it for real. The arrow keys still move you through the page." },
]);
$("#tour").addEventListener("click", () => guided.start());
$("#tour-here").addEventListener("click", () => guided.start(guided.steps.findIndex((s) => $(typeof s.target === "function" ? s.target() : s.target).closest("[data-chapter]").id === chapter)));

// ---- start
const NO_START = "The program could not start. Check your connection and press Commit to try again. It needs a current version of Chrome, Edge, Firefox or Safari.";
async function begin(message) {
  const id = await firstCommit(message);
  await startPlay();
  await Promise.all([rename(), crumbs()]);
  document.body.dataset.ready = "yes";
  return id;
}
place();
document.fonts.ready.then(place);
inTurn(() => begin("Order a margherita")).catch((e) => {
  console.error(e);
  $("#receipt").textContent = NO_START;
});
