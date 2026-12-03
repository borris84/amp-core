// Accessibility checks run in the page by ui-check.py (no outside code). Returns a
// list of problems. They follow WCAG 2.1 A/AA:
//  - every visible control has an accessible name (1.3.1, 4.1.2)
//  - tables have a caption and header cells with a scope (1.3.1)
//  - one h1, and heading levels don't skip (1.3.1, 2.4.6)
//  - the page has a language (3.1.1), ids are unique (4.1.1)
//  - text contrast is at least 4.5:1, or 3:1 for large text (1.4.3)
//  - live regions for messages are there (4.1.3)
(() => {
  const problems = [];
  const visible = (e) => {
    if (e.closest(".sr-only")) return true;  // read out, though not shown
    const r = e.getBoundingClientRect(), s = getComputedStyle(e);
    return r.width > 0 && r.height > 0 && s.visibility !== "hidden" && s.display !== "none";
  };
  const desc = (e) => e.tagName.toLowerCase() + (e.id ? "#" + e.id : "") +
    (e.name ? `[name=${e.name}]` : "") + (e.className && typeof e.className === "string" ? "." + e.className.split(" ")[0] : "");
  const name = (e) => {
    if (e.getAttribute("aria-label")) return e.getAttribute("aria-label").trim();
    const lb = e.getAttribute("aria-labelledby");
    if (lb) return lb.split(/\s+/).map((id) => document.getElementById(id)?.textContent || "").join(" ").trim();
    if (e.labels && e.labels.length) return [...e.labels].map((l) => l.textContent).join(" ").trim();
    if (e.tagName === "BUTTON" || e.tagName === "A") return e.textContent.trim();
    return (e.getAttribute("title") || "").trim();
  };

  if (!document.documentElement.lang) problems.push("the page has no lang");
  const ids = {};
  document.querySelectorAll("[id]").forEach((e) => { ids[e.id] = (ids[e.id] || 0) + 1; });
  for (const [id, n] of Object.entries(ids)) if (n > 1) problems.push(`id "${id}" is used ${n} times`);

  document.querySelectorAll("input, select, textarea, button, a[href]").forEach((e) => {
    if (e.type === "hidden" || !visible(e)) return;
    if (!name(e)) problems.push(`${desc(e)} has no accessible name`);
  });

  document.querySelectorAll("table").forEach((t) => {
    if (!visible(t) || !t.rows.length) return;
    if (!t.caption || !t.caption.textContent.trim()) problems.push(`table ${desc(t)} has no caption`);
    t.querySelectorAll("th").forEach((th) => {
      if (!th.getAttribute("scope")) problems.push(`a header cell in ${desc(t)} has no scope: "${th.textContent.trim()}"`);
    });
  });

  const hs = [...document.querySelectorAll("h1, h2, h3, h4, h5, h6")].filter(visible);
  if (hs.filter((h) => h.tagName === "H1").length !== 1) problems.push("there should be one h1");
  let last = 0;
  for (const h of hs) {
    const lvl = +h.tagName[1];
    if (last && lvl > last + 1) problems.push(`heading "${h.textContent.trim()}" (h${lvl}) skips a level after h${last}`);
    if (!h.textContent.trim()) problems.push(`an empty h${lvl}`);
    last = lvl;
  }

  if (!document.querySelector('[role=status], [role=alert], [aria-live]')) problems.push("no live region for messages");

  // Contrast of the text that is shown
  const rgb = (c) => (c.match(/[\d.]+/g) || []).map(Number);
  const lum = ([r, g, b]) => {
    const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; };
    return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b);
  };
  const bgOf = (e) => {
    for (let n = e; n; n = n.parentElement) {
      const c = rgb(getComputedStyle(n).backgroundColor);
      if (c.length >= 3 && (c.length < 4 || c[3] > 0.5)) return c.slice(0, 3);
    }
    return [255, 255, 255];
  };
  const seen = new Set();
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  for (let t = walker.nextNode(); t; t = walker.nextNode()) {
    const e = t.parentElement;
    if (!t.textContent.trim() || !e || seen.has(e) || e.closest(".sr-only, script, style, option")) continue;
    seen.add(e);
    const r = e.getBoundingClientRect();
    if (!r.width || !r.height || getComputedStyle(e).visibility === "hidden") continue;
    if (e.closest(".hidden")) continue;
    const s = getComputedStyle(e);
    let fg = rgb(s.color);
    const op = parseFloat(s.opacity) * (e.closest(".offline") ? 0.6 : 1);
    const bg = bgOf(e);
    if (op < 1) fg = fg.map((v, i) => v * op + bg[i] * (1 - op));
    const l1 = lum(fg.slice(0, 3)), l2 = lum(bg);
    const ratio = (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
    const size = parseFloat(s.fontSize), bold = parseInt(s.fontWeight) >= 700;
    const need = size >= 24 || (bold && size >= 18.66) ? 3 : 4.5;
    if (ratio < need) problems.push(`contrast ${ratio.toFixed(2)}:1 (needs ${need}) for "${t.textContent.trim().slice(0, 30)}" in ${desc(e)}`);
  }
  return problems;
})()
