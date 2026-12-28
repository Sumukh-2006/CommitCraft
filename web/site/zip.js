// zip.js: the smallest zip file that holds a repository. Nothing is compressed: Git's objects already are.
const table = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n;
});
const crc = (b) => {
  let c = ~0;
  for (const x of b) c = table[(c ^ x) & 255] ^ (c >>> 8);
  return ~c >>> 0;
};

export function zip(files, top) {
  const parts = [];
  const index = [];
  let at = 0;
  for (const [path, f] of files) {
    if (f.link !== undefined) continue;
    const name = new TextEncoder().encode(`${top}/${path}${f.dir ? "/" : ""}`);
    const data = f.data ?? new Uint8Array();
    const h = new DataView(new ArrayBuffer(30));
    const c = new DataView(new ArrayBuffer(46));
    [[0, 0x04034b50], [14, crc(data)], [18, data.length], [22, data.length]].forEach(([o, v]) => h.setUint32(o, v, true));
    [[4, 20], [6, 0x800], [12, 0x5a21], [26, name.length]].forEach(([o, v]) => h.setUint16(o, v, true));
    [[0, 0x02014b50], [16, crc(data)], [20, data.length], [24, data.length], [38, (((f.dir ? 0o40755 : 0o100644) << 16) | (f.dir ? 16 : 0)) >>> 0], [42, at]].forEach(([o, v]) => c.setUint32(o, v, true));
    [[4, 0x314], [6, 20], [8, 0x800], [14, 0x5a21], [28, name.length]].forEach(([o, v]) => c.setUint16(o, v, true));
    parts.push(h, name, data);
    index.push(c, name);
    at += 30 + name.length + data.length;
  }
  const size = index.reduce((n, b) => n + b.byteLength, 0);
  const e = new DataView(new ArrayBuffer(22));
  e.setUint32(0, 0x06054b50, true);
  e.setUint16(8, index.length / 2, true);
  e.setUint16(10, index.length / 2, true);
  e.setUint32(12, size, true);
  e.setUint32(16, at, true);
  return new Blob([...parts, ...index, e], { type: "application/zip" });
}
