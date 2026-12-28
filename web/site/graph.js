// graph.js: the commit tree. Beads keep their identity between commands, so a new commit pushes the others down.
import { Spring, calm, move } from "./fx.js";

const NS = "http://www.w3.org/2000/svg";
const ROW = 46;
const LANE = 26;
const make = (tag, attrs = {}, parent) => {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  parent?.append(e);
  return e;
};

// main keeps the first lane; every other branch gets its own until it reaches a commit that has one.
export function lanes(s) {
  const by = new Map(s.commits.map((c) => [c.oid, c]));
  const lane = new Map();
  const heads = s.refs.filter((r) => r.name.startsWith("refs/heads/")).sort((a, b) => (b.name === "refs/heads/main") - (a.name === "refs/heads/main"));
  let next = 0;
  for (const start of [...heads.map((r) => r.oid), s.at, ...s.commits.map((c) => c.oid)]) {
    let used = false;
    for (let c = by.get(start); c && !lane.has(c.oid); c = by.get(c.parents[0])) {
      lane.set(c.oid, next);
      used = true;
    }
    if (used) next++;
  }
  return lane;
}

export function graph(svg, open) {
  const lines = make("g", { class: "lines" }, svg);
  const beads = make("g", {}, svg);
  const nodes = new Map();
  let edges = [];

  const frame = (dt) => {
    let busy = false;
    for (const n of nodes.values()) {
      if (calm.matches) for (const k of ["x", "y", "r"]) Object.assign(n[k], { value: n[k].target, speed: 0 });
      for (const k of ["x", "y", "r"]) busy = n[k].step(dt) || busy;
      n.g.setAttribute("transform", `translate(${n.x.value.toFixed(1)} ${n.y.value.toFixed(1)})`);
      n.bead.setAttribute("transform", `scale(${Math.max(n.r.value, 0).toFixed(3)})`);
    }
    for (const e of edges) {
      const [ax, ay, bx, by] = [e.a.x.value, e.a.y.value, e.b.x.value, e.b.y.value];
      const m = by - Math.min(ROW, by - ay) / 2;
      e.p.setAttribute("d", ax === bx ? `M${ax} ${ay}V${by}` : ax < bx ? `M${ax} ${ay}C${ax} ${ay + 26} ${bx} ${ay + 10} ${bx} ${ay + ROW}V${by}` : `M${ax} ${ay}V${by - ROW}C${ax} ${m} ${bx} ${m} ${bx} ${by}`);
    }
    return busy;
  };

  return function draw(s) {
    const lane = lanes(s);
    const wide = Math.max(0, ...lane.values()) * LANE;
    const live = new Set(s.commits.map((c) => c.oid));
    for (const [oid, n] of nodes)
      if (!live.has(oid)) {
        n.g.remove();
        nodes.delete(oid);
      }
    s.commits.forEach((c, i) => {
      const x = 20 + lane.get(c.oid) * LANE;
      const y = 26 + i * ROW;
      let n = nodes.get(c.oid);
      if (!n) {
        const g = make("g", { class: "commit", tabindex: "0", role: "button" }, beads);
        const from = nodes.get(c.parents[0]);
        n = { g, x: new Spring(from?.x.value ?? x, 170, 17), y: new Spring(from?.y.value ?? y, 170, 17), r: new Spring(0, 260, 13) };
        make("rect", { x: -16, y: -20, width: 900, height: 40, rx: 10, class: "hit" }, g);
        n.bead = make("g", {}, g);
        make("circle", { r: 10, class: "bead" }, n.bead);
        make("ellipse", { cx: -3, cy: -4, rx: 3.4, ry: 2.2, class: "shine" }, n.bead);
        n.text = make("text", { y: 5 }, g);
        const go = () => open(c.oid);
        g.addEventListener("click", go);
        g.addEventListener("keydown", (e) => (e.key === "Enter" || e.key === " ") && (e.preventDefault(), go()));
        nodes.set(c.oid, n);
      }
      n.x.target = x;
      n.y.target = y;
      n.r.target = 1;
      n.g.setAttribute("class", `commit lane${Math.min(lane.get(c.oid), 3)}${c.oid === s.at ? " here" : ""}`);
      n.g.setAttribute("aria-label", `Show commit ${c.oid.slice(0, 7)}, ${c.subject}`);
      n.text.textContent = "";
      n.text.setAttribute("x", 20 + wide + 14 - x);
      const names = s.refs.filter((r) => r.oid === c.oid);
      if (!s.on && c.oid === s.at) make("tspan", { class: "ref head" }, n.text).textContent = "HEAD  ";
      for (const r of names) {
        const t = make("tspan", { class: r.name === s.on ? "ref head" : "ref" }, n.text);
        t.textContent = `${r.name.replace(/^refs\/(heads|tags|remotes)\//, "")}${r.name === s.on ? " (you are here)" : ""}  `;
      }
      make("tspan", {}, n.text).textContent = c.subject.length > 40 ? `${c.subject.slice(0, 39)}…` : c.subject;
    });
    lines.textContent = "";
    edges = s.commits.flatMap((c) =>
      c.parents.filter((p) => nodes.has(p)).map((p, k) => ({ a: nodes.get(c.oid), b: nodes.get(p), p: make("path", { class: `lane${Math.min(k ? lane.get(p) : lane.get(c.oid), 3)}` }, lines) })),
    );
    svg.setAttribute("height", 26 + s.commits.length * ROW);
    move(frame);
    frame(0);
  };
}
