// fx.js: springs, letters that react, buttons that lean, edges that bend light, and the field behind the page.
export const calm = matchMedia("(prefers-reduced-motion: reduce)");
export const touch = matchMedia("(hover: none)");
const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x));

// ---- one loop for everything that moves. A mover returns false once it has settled.
const movers = new Set();
let last = 0;
let running = false;
function tick(now) {
  const dt = Math.min((now - last) / 1000, 1 / 30);
  last = now;
  for (const m of [...movers]) if (m(dt, now / 1000) === false) movers.delete(m);
  if (movers.size) requestAnimationFrame(tick);
  else running = false;
}
export function move(m) {
  movers.add(m);
  if (!running) {
    running = true;
    last = performance.now();
    requestAnimationFrame(tick);
  }
}

export class Spring {
  constructor(value = 0, stiffness = 170, damping = 18) {
    Object.assign(this, { value, target: value, speed: 0, stiffness, damping });
  }
  step(dt) {
    this.speed += ((this.target - this.value) * this.stiffness - this.speed * this.damping) * dt;
    this.value += this.speed * dt;
    if (Math.abs(this.speed) + Math.abs(this.target - this.value) < 0.01) {
      this.value = this.target;
      this.speed = 0;
      return false;
    }
    return true;
  }
}

export const pointer = { x: -999, y: -999, vx: 0, vy: 0, on: false, quiet: false };
addEventListener("pointermove", (e) => {
  if (e.pointerType === "touch") return;
  pointer.vx += e.clientX - (pointer.on ? pointer.x : e.clientX);
  pointer.vy += e.clientY - (pointer.on ? pointer.y : e.clientY);
  Object.assign(pointer, { x: e.clientX, y: e.clientY, on: true });
  pointer.quiet = !!e.target.closest?.("button, a, input, textarea, .panel, .slab, nav");
});
document.documentElement.addEventListener("pointerleave", () => (pointer.on = false));

// ---- headlines whose letters widen near the cursor, and can fall down
export function kinetic(el) {
  const words = el.textContent.trim();
  el.setAttribute("aria-label", words.replace(/\s+/g, " "));
  const letters = [];
  const lines = [...el.querySelectorAll(".line")];
  for (const line of lines.length ? lines : [el]) {
    const text = line.textContent.trim();
    line.textContent = "";
    for (const word of text.split(/\s+/)) {
      const w = document.createElement("span");
      w.className = "word";
      w.setAttribute("aria-hidden", "true");
      for (const ch of word) {
        const s = document.createElement("span");
        s.className = "letter";
        s.textContent = ch;
        w.append(s);
        letters.push({ s, fat: new Spring(0, 140, 13), x: new Spring(0), y: new Spring(0, 90, 11), r: new Spring(0, 90, 11) });
      }
      line.append(w, " ");
    }
  }
  let near = false;
  const frame = (dt) => {
    let busy = false;
    for (const l of letters) {
      for (const k of ["fat", "x", "y", "r"]) busy = l[k].step(dt) || busy;
      const f = l.fat.value;
      l.s.style.fontVariationSettings = `"wdth" ${(100 + 25 * clamp(f, -1.4, 1)).toFixed(1)}, "wght" ${(680 + 220 * clamp(f, -2, 1)).toFixed(0)}`;
      const still = !l.y.value && !l.r.value;
      l.s.style.transform = still ? "" : `translateY(${l.y.value.toFixed(1)}px) rotate(${l.r.value.toFixed(1)}deg)`;
    }
    return busy || near;
  };
  const aim = () => {
    if (calm.matches || touch.matches) return;
    const box = el.getBoundingClientRect();
    const R = 190;
    near = pointer.x > box.left - R && pointer.x < box.right + R && pointer.y > box.top - R && pointer.y < box.bottom + R;
    const spots = near ? letters.map((l) => l.s.getBoundingClientRect()) : [];
    letters.forEach((l, i) => {
      const b = spots[i];
      const d = b ? Math.hypot(pointer.x - b.left - b.width / 2, pointer.y - b.top - b.height / 2) : R;
      l.fat.target = d < R ? Math.cos((d / R) * (Math.PI / 2)) ** 2 : 0;
    });
    move(frame);
  };
  let due = false;
  addEventListener("pointermove", () => {
    if (due) return;
    due = true;
    requestAnimationFrame(() => {
      due = false;
      aim();
    });
  });
  return {
    wave(from = -1.4) { // letters start thin and settle one after another
      if (calm.matches) return;
      letters.forEach((l, i) => {
        l.fat.value = from;
        l.fat.target = from;
        frame(0);
        setTimeout(() => {
          l.fat.target = 0;
          move(frame);
        }, 60 + i * 26);
      });
      move(frame);
    },
    fall(down) {
      if (calm.matches) return;
      letters.forEach((l, i) => {
        l.y.target = down ? 26 + ((i * 37) % 60) : 0;
        l.r.target = down ? ((i * 53) % 70) - 35 : 0;
      });
      move(frame);
    },
  };
}

// ---- buttons that lean toward the cursor
export function magnetic(el, pull = 0.28) {
  if (touch.matches) return;
  const x = new Spring(0, 220, 14);
  const y = new Spring(0, 220, 14);
  const frame = (dt) => {
    const a = x.step(dt);
    const b = y.step(dt);
    el.style.translate = `${x.value.toFixed(2)}px ${y.value.toFixed(2)}px`;
    return a || b;
  };
  const set = (a, b) => {
    x.target = a;
    y.target = b;
    move(frame);
  };
  el.addEventListener("pointermove", (e) => {
    if (calm.matches || el.disabled) return;
    const box = el.getBoundingClientRect();
    set((e.clientX - box.left - box.width / 2) * pull, (e.clientY - box.top - box.height / 2) * pull);
  });
  el.addEventListener("pointerleave", () => set(0, 0));
}

// ---- liquid glass: bend what is behind the edge of an element. Only Chromium can filter a backdrop with SVG;
// elsewhere the plain blur in the style sheet stays.
const bends = CSS.supports("backdrop-filter", "url(#x)") && /Chrom(e|ium)\//.test(navigator.userAgent);
let ids = 0;
export function glass(el, { depth = 18, strength = 46, blur = 1.5 } = {}) {
  if (!bends) return;
  const id = `glass-${++ids}`;
  const holder = document.createElement("div");
  holder.className = "defs";
  holder.setAttribute("aria-hidden", "true");
  document.body.append(holder);
  const draw = () => {
    const w = Math.round(el.offsetWidth);
    const h = Math.round(el.offsetHeight);
    if (!w || !h) return;
    const r = Math.min(parseFloat(getComputedStyle(el).borderTopLeftRadius) || 0, w / 2, h / 2);
    const c = document.createElement("canvas");
    c.width = w;
    c.height = h;
    const g = c.getContext("2d");
    const img = g.createImageData(w, h);
    for (let y = 0; y < h; y++)
      for (let x = 0; x < w; x++) {
        const px = x + 0.5 - w / 2;
        const py = y + 0.5 - h / 2;
        const qx = Math.abs(px) - (w / 2 - r);
        const qy = Math.abs(py) - (h / 2 - r);
        const inside = -(Math.hypot(Math.max(qx, 0), Math.max(qy, 0)) + Math.min(Math.max(qx, qy), 0) - r);
        const k = inside < depth ? (1 - Math.max(inside, 0) / depth) ** 2 : 0;
        let nx = qx > 0 && qy > 0 ? qx : qx > qy ? 1 : 0;
        let ny = qx > 0 && qy > 0 ? qy : qx > qy ? 0 : 1;
        const n = Math.hypot(nx, ny) || 1;
        nx = (nx / n) * Math.sign(px);
        ny = (ny / n) * Math.sign(py);
        const i = 4 * (y * w + x);
        img.data[i] = 128 - 127 * nx * k;
        img.data[i + 1] = 128 - 127 * ny * k;
        img.data[i + 2] = 128;
        img.data[i + 3] = 255;
      }
    g.putImageData(img, 0, 0);
    holder.innerHTML = `<svg width="0" height="0"><filter id="${id}" x="0" y="0" width="${w}" height="${h}" filterUnits="userSpaceOnUse" color-interpolation-filters="sRGB"><feImage href="${c.toDataURL()}" width="${w}" height="${h}" result="map"/><feDisplacementMap in="SourceGraphic" in2="map" scale="${strength}" xChannelSelector="R" yChannelSelector="G"/></filter></svg>`;
    el.style.backdropFilter = `url(#${id}) blur(${blur}px) saturate(1.3)`;
  };
  new ResizeObserver(draw).observe(el);
}

// ---- the field: particles gather into a commit graph, seen through water and a glass bead at the cursor
const QUAD = `#version 300 es
in vec2 p; out vec2 uv; void main(){ uv = p * .5 + .5; gl_Position = vec4(p, 0., 1.); }`;
const DOTS_V = `#version 300 es
in vec4 a; in float s; uniform vec2 size; uniform float dpr; out float tone; out float glow;
void main(){ tone = a.w; glow = s; gl_Position = vec4(a.x / size.x * 2. - 1., 1. - a.y / size.y * 2., 0., 1.); gl_PointSize = a.z * dpr; }`;
const DOTS_F = `#version 300 es
precision mediump float; in float tone; in float glow; out vec4 o;
void main(){ float d = length(gl_PointCoord - .5) * 2.; float k = smoothstep(1., .55, d) * glow;
vec3 c = tone < .5 ? vec3(.93, .96, 1.) : tone < 1.5 ? vec3(1., .72, .28) : vec3(1., .37, .42); o = vec4(c * k, k); }`;
const WATER = `#version 300 es
precision highp float; in vec2 uv; out vec4 o;
uniform sampler2D dots; uniform vec2 size; uniform vec3 waves[6]; uniform vec4 bead; uniform vec2 push; uniform float power, time, scroll, night;
vec3 ground(vec2 p){
  float y = p.y / size.y;
  vec3 c = mix(vec3(.16, .29, .96), vec3(.09, .16, .68), y);
  c += .09 * vec3(.35, .55, 1.) * (sin(p.x * .0032 + time * .12 + sin(p.y * .004)) * sin(p.y * .0041 - time * .09));
  vec2 g = mod(vec2(p.x, p.y + scroll * .2), 34.) - 17.;
  c += .17 * smoothstep(1.7, .7, length(g));
  return mix(c, vec3(.012, .018, .045), night) * mix(.55, 1., power) ;
}
vec3 look(vec2 p){ vec4 d = texture(dots, vec2(p.x / size.x, 1. - p.y / size.y)); return ground(p) * (1. - d.a * .9) + d.rgb; }
void main(){
  vec2 p = vec2(uv.x, 1. - uv.y) * size, q = p;
  for (int i = 0; i < 6; i++) { vec2 v = p - waves[i].xy; float r = length(v), t = waves[i].z; if (t < 0.) continue;
    float w = exp(-pow((r - t * 620.) / 70., 2.)) * exp(-t * 1.5); q -= v / max(r, 1.) * w * 34.; }
  vec2 c = p - bead.xy; float r = length(c);
  q -= push * exp(-r * r / 16000.);
  vec3 col; float R = bead.z;
  if (R > 2. && r < R) {
    vec2 n = c / R; float z = sqrt(1. - dot(n, n)), bend = (1. - z);
    vec2 m = bead.xy + c * (.52 + .9 * bend);
    col = vec3(look(m + n * bend * 9.).r, look(m).g, look(m - n * bend * 9.).b);
    col += pow(bend, 2.2) * .55 * vec3(.75, .86, 1.);
    col += .8 * smoothstep(.22, 0., length(n - vec2(-.38, -.46)));
    col *= smoothstep(1., .985, r / R) * .06 + .97;
  } else {
    col = look(q);
    float halo = smoothstep(R * 1.5, R, r) * step(2., R); col *= 1. - halo * .14;
  }
  o = vec4(col, 1.);
}`;

export function field(canvas) {
  try {
    return paint(canvas);
  } catch (e) { // the page works without it
    console.warn(e);
    canvas.classList.remove("on");
    return { scene() {}, wave() {}, burst() {}, power() {}, grow() {} };
  }
}

function paint(canvas) {
  const gl = canvas.getContext("webgl2", { antialias: false, alpha: false, powerPreference: "low-power" });
  const none = { scene() {}, wave() {}, burst() {}, power() {}, grow() {} };
  if (!gl) return none;
  const program = (v, f) => {
    const p = gl.createProgram();
    for (const [kind, text] of [[gl.VERTEX_SHADER, v], [gl.FRAGMENT_SHADER, f]]) {
      const s = gl.createShader(kind);
      gl.shaderSource(s, text);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
      gl.attachShader(p, s);
    }
    gl.linkProgram(p);
    return p;
  };
  let water, dots;
  try {
    water = program(QUAD, WATER);
    dots = program(DOTS_V, DOTS_F);
  } catch (e) {
    console.warn("no background effects:", e.message);
    return none;
  }
  canvas.classList.add("on");
  const at = (p, n) => gl.getUniformLocation(p, n);
  const u = Object.fromEntries(["dots", "size", "waves", "bead", "push", "power", "time", "scroll", "night"].map((n) => [n, at(water, n)]));
  const quad = gl.createVertexArray();
  gl.bindVertexArray(quad);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(gl.getAttribLocation(water, "p"));
  gl.vertexAttribPointer(gl.getAttribLocation(water, "p"), 2, gl.FLOAT, false, 0, 0);

  const N = innerWidth < 800 ? 700 : 1700;
  const data = new Float32Array(N * 5);
  const cloud = gl.createVertexArray();
  const buffer = gl.createBuffer();
  gl.bindVertexArray(cloud);
  gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
  gl.bufferData(gl.ARRAY_BUFFER, data.byteLength, gl.DYNAMIC_DRAW);
  gl.enableVertexAttribArray(gl.getAttribLocation(dots, "a"));
  gl.vertexAttribPointer(gl.getAttribLocation(dots, "a"), 4, gl.FLOAT, false, 20, 0);
  gl.enableVertexAttribArray(gl.getAttribLocation(dots, "s"));
  gl.vertexAttribPointer(gl.getAttribLocation(dots, "s"), 1, gl.FLOAT, false, 20, 16);

  const texture = gl.createTexture();
  const target = gl.createFramebuffer();
  let w = 0;
  let h = 0;
  let dpr = 1;
  const SHARP = [1, 0.6, 0.35]; // a slow computer gets fewer pixels, and in the end none
  let level = 0;
  let over = false;
  let drawn = ""; // what a still picture last showed
  let seen = 0;
  let took = 0;
  let frames = -30; // starting up is always slow, so that part does not count
  function pace() {
    const now = performance.now();
    const ms = now - seen;
    seen = now;
    if (ms > 400) return; // the tab was hidden, or something else held things up
    if (++frames > 0) took += ms;
    if (frames < 45) return;
    if (took / frames > 25) {
      level++;
      document.body.classList.add("lite");
      if (level === SHARP.length) {
        over = true;
        canvas.classList.remove("on");
      } else resize();
      frames = -10;
    } else frames = 0;
    took = 0;
  }
  canvas.addEventListener("webglcontextlost", () => {
    over = true;
    canvas.classList.remove("on");
  });
  function resize() {
    w = innerWidth;
    h = innerHeight;
    dpr = Math.min(devicePixelRatio || 1, 1.5) * SHARP[level];
    canvas.width = Math.max(1, w * dpr);
    canvas.height = Math.max(1, h * dpr);
    drawn = "";
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, canvas.width, canvas.height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
    for (const [k, v] of [[gl.TEXTURE_MIN_FILTER, gl.LINEAR], [gl.TEXTURE_MAG_FILTER, gl.LINEAR], [gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE]])
      gl.texParameteri(gl.TEXTURE_2D, k, v);
    gl.bindFramebuffer(gl.FRAMEBUFFER, target);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0);
  }

  let scene = "commit";
  let beads = 4; // commits on the hero's main line
  const power = new Spring(1, 30, 9);
  const night = new Spring(0, 40, 13);
  const radius = new Spring(0, 160, 15);
  const cx = new Spring(0, 190, 21);
  const cy = new Spring(0, 190, 21);
  const waves = [];
  const seed = (i, k) => {
    const x = Math.sin(i * 127.1 + k * 311.7) * 43758.5453;
    return x - Math.floor(x);
  };
  const ps = Array.from({ length: N }, (_, i) => ({ x: seed(i, 1) * innerWidth, y: seed(i, 2) * innerHeight, vx: 0, vy: 0, size: 1.6 + seed(i, 3) * 2.2, tone: 0, glow: 0 }));

  // Where particle i belongs: on the graph in the opening, scattered and faint behind the rest.
  function home(i, t) {
    const a = seed(i, 4);
    const b = seed(i, 5);
    if (scene !== "commit") {
      const drift = 14;
      return [b * w + Math.sin(t * 0.3 + i) * drift, seed(i, 6) * h + Math.cos(t * 0.25 + i * 1.7) * drift, 0, i % 4 ? 0 : 0.3];
    }
    const small = w < 800;
    const x0 = small ? w * 0.06 : w * 0.53;
    const x1 = small ? w * 0.94 : w * 0.95;
    const y = small ? h * 0.845 : h * 0.6;
    const up = small ? h * 0.06 : h * 0.2;
    const gap = (x1 - x0) / 6;
    const bob = Math.sin(t * 0.8 + b * 6) * 2;
    if (a < 0.5) {
      const k = Math.min(Math.floor((a / 0.5) * (beads + 2)), beads + 1);
      const ang = seed(i, 7) * 6.283 + t * (0.12 + 0.1 * (k % 3));
      const rr = Math.sqrt(b) * (small ? 13 : 23);
      const side = k >= beads; // the last two beads sit on the branch
      const x = side ? x0 + gap * (1.75 + (k - beads) * 1.2) : x0 + gap * k * (beads > 5 ? 5 / (beads - 1) : 1);
      return [x + Math.cos(ang) * rr, y - (side ? up : 0) + Math.sin(ang) * rr, side ? 1 : 0, 0.95];
    }
    if (a < 0.72) return [x0 + b * gap * Math.min(beads - 1, 5), y + (seed(i, 8) - 0.5) * 4 + bob, 0, 0.8];
    if (a < 0.9) {
      const u = b * 4.0; // leaves main at bead 1, runs along the branch, comes back at bead 5
      const s = u < 1 ? u : u > 3 ? 4 - u : 1;
      const lift = s * s * (3 - 2 * s);
      return [x0 + gap * (1 + u), y - up * lift + (seed(i, 8) - 0.5) * 4, 1, 0.75];
    }
    return [b * w, seed(i, 6) * h + bob * 3, 0, 0.28];
  }

  function frame(dt, t) {
    if (over) return false;
    pace();
    const still = calm.matches;
    if (still) { // draw only when something is different
      const now = [scene, beads, scrollY, power.value, night.value, power.target].join();
      if (now === drawn) return !document.hidden;
      drawn = now;
    } else drawn = "";
    power.step(dt);
    night.step(dt);
    const wide = pointer.on && !touch.matches && !still && power.target > 0.5;
    radius.target = !wide ? 0 : pointer.quiet ? 0 : scene === "commit" ? 74 : 46;
    radius.step(dt);
    cx.target = pointer.x;
    cy.target = pointer.y;
    if (radius.value < 1) {
      cx.value = pointer.x;
      cy.value = pointer.y;
    }
    cx.step(dt);
    cy.step(dt);
    pointer.vx *= Math.exp(-dt * 7);
    pointer.vy *= Math.exp(-dt * 7);
    const off = power.target < 0.5;
    for (let i = 0; i < N; i++) {
      const p = ps[i];
      const [hx, hy, tone, glow] = home(i, still ? 0 : t);
      if (still) Object.assign(p, { x: hx, y: hy });
      else if (off) {
        p.vy += (900 + seed(i, 9) * 700) * dt; // no power: everything drops
        p.vx *= 0.99;
        if (p.y > h - 3) {
          p.y = h - 3;
          p.vy *= -0.32;
          p.vx *= 0.8;
        }
      } else {
        const pull = scene === "commit" ? 26 + seed(i, 3) * 22 : 9;
        p.vx += ((hx - p.x) * pull - p.vx * 6.4) * dt;
        p.vy += ((hy - p.y) * pull - p.vy * 6.4) * dt;
        if (wide) {
          const dx = p.x - pointer.x;
          const dy = p.y - pointer.y;
          const d = Math.hypot(dx, dy) || 1;
          if (d < 120) {
            const f = (1 - d / 120) * 2600 * dt;
            p.vx += (dx / d) * f;
            p.vy += (dy / d) * f;
          }
        }
      }
      if (!still) {
        p.x += p.vx * dt;
        p.y += p.vy * dt;
      }
      p.tone = tone;
      p.glow += ((off ? 0.25 : glow) - p.glow) * Math.min(1, dt * 4 + (still ? 1 : 0));
      data.set([p.x, p.y, p.size * (scene === "commit" ? 1.25 : 1), p.tone, p.glow], i * 5);
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, target);
    gl.viewport(0, 0, canvas.width, canvas.height);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    gl.useProgram(dots);
    gl.uniform2f(at(dots, "size"), w, h);
    gl.uniform1f(at(dots, "dpr"), dpr);
    gl.bindVertexArray(cloud);
    gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
    gl.bufferSubData(gl.ARRAY_BUFFER, 0, data);
    gl.drawArrays(gl.POINTS, 0, N);

    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.disable(gl.BLEND);
    gl.useProgram(water);
    gl.uniform1i(u.dots, 0);
    gl.uniform2f(u.size, w, h);
    const flat = new Float32Array(18).fill(-1);
    for (const v of waves) v.t += dt;
    while (waves.length && waves[0].t > 2.6) waves.shift();
    waves.slice(-6).forEach((v, i) => flat.set([v.x, v.y, v.t], i * 3));
    gl.uniform3fv(u.waves, flat);
    gl.uniform4f(u.bead, cx.value, cy.value, Math.max(radius.value, 0), 0);
    gl.uniform2f(u.push, clamp(pointer.vx, -90, 90) * (still ? 0 : 0.5), clamp(pointer.vy, -90, 90) * (still ? 0 : 0.5));
    gl.uniform1f(u.power, power.value);
    gl.uniform1f(u.night, night.value);
    gl.uniform1f(u.time, still ? 0 : t);
    gl.uniform1f(u.scroll, scrollY);
    gl.bindVertexArray(quad);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    return !document.hidden;
  }
  resize();
  addEventListener("resize", resize);
  document.addEventListener("visibilitychange", () => !document.hidden && !over && move(frame));
  move(frame);
  return {
    scene: (name) => (scene = name),
    wave: (x, y) => !calm.matches && waves.push({ x, y, t: 0 }),
    burst(x, y) {
      if (calm.matches) return;
      ps.forEach((p, i) => {
        if (i % 3) return;
        const a = seed(i, 10) * 6.283;
        const v = 300 + seed(i, 11) * 900;
        Object.assign(p, { x, y, vx: Math.cos(a) * v, vy: Math.sin(a) * v });
      });
    },
    power(on) {
      power.target = on ? 1 : 0;
      night.target = on ? 0 : 1;
    },
    grow: (n) => (beads = Math.min(n, 6)),
  };
}
