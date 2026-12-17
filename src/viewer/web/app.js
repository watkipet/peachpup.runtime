const byId = (id) => document.getElementById(id);
const tree = byId("tree");
const search = byId("search");
const viewport = byId("viewport");
const stage = byId("stage");
const details = byId("details");
const status = byId("status");
const cardWidth = 194;
const portHeight = 21;
const portOrigin = 59;
const expanded = new Set(["[]"]);

let graph;
let path = [];
let selected = null;
let view = {x: 0, y: 0, scale: 1, width: 0, height: 0};

function element(tag, className = "", text = "") {
  const result = document.createElement(tag);
  result.className = className;
  result.textContent = text;
  return result;
}

function svg(tag, attributes) {
  const result = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [key, value] of Object.entries(attributes)) {
    result.setAttribute(key, value);
  }
  return result;
}

function pathKey(parts) { return JSON.stringify(parts); }

function linkedBlocks(node) {
  return node.blockValue === undefined ? node.children ?? [] : [{name: "", definition: node.blockValue}];
}

function linkLabel(name) { return name || "Stored block"; }

function lookup(parts) {
  let node = graph.definitions[graph.root];
  for (const name of parts) {
    const child = linkedBlocks(node).find((entry) => entry.name === name);
    if (!child) return null;
    node = graph.definitions[child.definition];
  }
  return node;
}

function go(parts) {
  const hash = "#/" + parts.map((part) => part ? encodeURIComponent(part).replaceAll("~", "%7E") : "~").join("/");
  if (location.hash !== hash) history.pushState(null, "", hash);
  selectPath(parts);
}

function selectPath(parts) {
  path = lookup(parts) ? parts : [];
  selected = null;
  for (let depth = 0; depth <= path.length; depth++) {
    expanded.add(pathKey(path.slice(0, depth)));
  }
  render();
}

function readPath() {
  try {
    return location.hash.startsWith("#/") && location.hash.length > 2
      ? location.hash.slice(2).split("/").map((part) => part === "~" ? "" : decodeURIComponent(part))
      : [];
  } catch {
    return [];
  }
}

function treeButton(name, node, parts) {
  const button = element("button", "tree-name", name);
  button.type = "button";
  button.title = node.name;
  if (pathKey(parts) === pathKey(path)) button.setAttribute("aria-current", "page");
  button.addEventListener("click", () => go(parts));
  return button;
}

function treeNode(name, node, parts) {
  const item = element("li");
  const row = element("div", "tree-row");
  const key = pathKey(parts);
  const links = linkedBlocks(node);
  const hasChildren = links.length > 0;
  if (hasChildren) {
    const open = expanded.has(key);
    const toggle = element("button", "tree-toggle", open ? "▾" : "▸");
    toggle.type = "button";
    toggle.setAttribute("aria-expanded", String(open));
    toggle.setAttribute("aria-label", (open ? "Collapse " : "Expand ") + name);
    toggle.addEventListener("click", () => {
      if (open) expanded.delete(key);
      else expanded.add(key);
      renderTree();
      const buttons = Array.from(tree.querySelectorAll("[data-tree-key]"));
      buttons.find((button) => button.dataset.treeKey === key)?.focus();
    });
    toggle.dataset.treeKey = key;
    row.append(toggle);
  } else {
    row.append(element("span", "tree-spacer"));
  }
  row.append(treeButton(name, node, parts));
  item.append(row);
  if (hasChildren && expanded.has(key)) {
    const list = element("ul", "tree-list");
    for (const child of links) {
      list.append(treeNode(linkLabel(child.name), graph.definitions[child.definition], [...parts, child.name]));
    }
    item.append(list);
  }
  return item;
}

function renderTree() {
  const query = search.value.trim().toLocaleLowerCase();
  const root = lookup([]);
  const list = element("ul", "tree-list");
  if (!query) {
    list.append(treeNode(root.name, root, []));
  } else {
    const remaining = [{name: root.name, node: root, parts: []}];
    let visited = 0;
    while (remaining.length && visited < 6000 && list.children.length < 150) {
      const {name, node, parts} = remaining.pop();
      visited++;
      const label = parts.length ? parts.map(linkLabel).join(" / ") : name;
      if ((label + " " + node.name).toLocaleLowerCase().includes(query)) {
        const item = element("li", "tree-row");
        item.append(treeButton(label, node, parts));
        list.append(item);
      }
      for (const child of [...linkedBlocks(node)].reverse()) {
        remaining.push({name: child.name, node: graph.definitions[child.definition], parts: [...parts, child.name]});
      }
    }
    if (remaining.length) list.append(element("li", "tree-empty", "Refine your search for more matches."));
    if (!list.children.length) list.append(element("li", "tree-empty", "No matching blocks."));
  }
  tree.replaceChildren(list);
}

function renderBreadcrumbs(node) {
  const nav = byId("breadcrumbs");
  nav.replaceChildren();
  const labels = [lookup([]).name, ...path.map(linkLabel)];
  labels.forEach((name, index) => {
    if (index) nav.append(element("span", "crumb-separator", "/"));
    if (index === labels.length - 1) {
      const current = element("span", "current-crumb", name);
      current.setAttribute("aria-current", "page");
      nav.append(current);
    } else {
      const crumb = element("button", "", name);
      crumb.type = "button";
      crumb.addEventListener("click", () => go(path.slice(0, index)));
      nav.append(crumb);
    }
  });
  const blocks = node.children?.length ?? 0;
  const wires = node.connections.length;
  byId("stats").textContent = `${blocks} ${blocks === 1 ? "block" : "blocks"} · ${wires} ${wires === 1 ? "connection" : "connections"}`;
}

function portsSection(title, ports) {
  const section = element("section");
  section.append(element("h3", "", title));
  if (!ports.length) {
    section.append(element("p", "no-ports", "None"));
    return section;
  }
  const list = element("ul", "port-details");
  for (const port of ports) {
    const item = element("li");
    item.append(element("code", "", port.name), element("span", "", port.type));
    list.append(item);
  }
  section.append(list);
  return section;
}

const editor = {
  dialog: byId("source-dialog"),
  path: byId("source-path"),
  location: byId("source-location"),
  code: byId("source-code"),
  status: byId("source-status"),
  close: byId("source-close"),
  retry: byId("source-retry"),
  apply: byId("source-apply"),
  busy: false,
};

function editorBusy(busy) {
  editor.busy = busy;
  editor.close.disabled = busy;
  editor.retry.disabled = busy;
  editor.code.disabled = busy || !editor.revision;
  editor.apply.disabled = editor.code.disabled || editor.code.value === editor.original;
}

async function sourceRequest(action, headers = {}, body = "") {
  const response = await fetch(`/api/source/${editor.definition}/${action}`, {
    method: "POST",
    headers: {"X-PeachPup-Editor": "1", ...headers},
    body,
  });
  if (!response.ok) {
    throw new Error(await response.text());
  }
  return response;
}

async function loadSource() {
  editor.revision = null;
  editor.retry.hidden = true;
  editor.location.hidden = true;
  editor.status.textContent = "Opening source…";
  editorBusy(true);
  try {
    const {source, revision, location} = await (await sourceRequest("open")).json();
    editor.endings = source.match(/\r\n|\r|\n/g) ?? [];
    editor.code.value = source;
    editor.original = editor.code.value;
    editor.revision = revision;
    editor.location.textContent = location;
    editor.location.hidden = !location;
    editor.status.textContent = "";
  } catch (error) {
    editor.status.textContent = error.message;
    editor.retry.hidden = false;
  } finally {
    editorBusy(false);
    (editor.revision ? editor.code : editor.retry).focus();
  }
}

function showEditor(block) {
  editor.definition = graph.definitions.indexOf(block);
  editor.path.textContent = block.sourcePath;
  editor.code.value = "";
  editor.dialog.showModal();
  loadSource();
}

function editedSource() {
  const original = editor.original.split("\n");
  const edited = editor.code.value.split("\n");
  const endings = editor.endings;
  let prefix = 0;
  while (prefix < original.length && original[prefix] === edited[prefix]) {
    prefix++;
  }
  let suffix = 0;
  while (suffix < Math.min(original.length, edited.length) - prefix &&
         original[original.length - suffix - 1] === edited[edited.length - suffix - 1]) {
    suffix++;
  }
  const offset = original.length - edited.length;
  return edited.map((line, i) => {
    if (i === edited.length - 1) return line;
    const index = i >= edited.length - suffix ? i + offset : i;
    return line + (endings[index] ?? endings[0] ?? "\n");
  }).join("");
}

editor.close.addEventListener("click", () => editor.dialog.close());
editor.dialog.addEventListener("cancel", (event) => {
  if (editor.busy) event.preventDefault();
});
editor.retry.addEventListener("click", loadSource);
editor.code.addEventListener("input", () => editorBusy(false));
editor.apply.addEventListener("click", async () => {
  const edited = editedSource();
  editor.status.textContent = "Building and validating the module…";
  editorBusy(true);
  try {
    const response = await sourceRequest("apply", {"X-PeachPup-Revision": editor.revision}, edited);
    editor.status.textContent = await response.text();
    editor.revision = null;
  } catch (error) {
    editor.status.textContent = error.message;
  } finally {
    editorBusy(false);
    (editor.revision ? editor.code : editor.close).focus();
  }
});

function renderDetails(node) {
  const picked = node.children?.find((child) => child.name === selected);
  const block = picked ? graph.definitions[picked.definition] : node;
  const label = picked?.name ?? (path.length ? linkLabel(path.at(-1)) : undefined);
  const context = element("p", "context", label && label !== block.name ? label : "Block details");
  details.replaceChildren(context, element("h2", "", block.name),
    element("p", "evaluation", block.evaluation === "clocked" ? "Clocked" : "Functional"));
  if (picked) {
    const open = element("button", "open", "Open block");
    open.type = "button";
    open.addEventListener("click", () => go([...path, picked.name]));
    details.append(open);
  }
  if (block.blockValue !== undefined) {
    const open = element("button", "open", "Open stored block");
    open.type = "button";
    open.addEventListener("click", () => go(picked ? [...path, picked.name, ""] : [...path, ""]));
    details.append(open);
  }
  if (block.sourcePath) {
    const open = element("button", "open", "Edit source");
    open.type = "button";
    open.addEventListener("click", () => showEditor(block));
    details.append(open);
  }
  details.append(portsSection("Inputs", block.inputs), portsSection("Outputs", block.outputs));
  const edges = picked ? node.connections.filter((edge) =>
    edge.from.child === picked.name || edge.to.child === picked.name) : node.connections;
  if (edges.length) {
    const section = element("section");
    const list = element("ul", "connection-list");
    for (const {from, to} of edges) {
      list.append(element("li", "", `${from.child || "Input"}.${from.port} → ${to.child || "Output"}.${to.port}`));
    }
    section.append(element("h3", "", "Connections"), list);
    details.append(section);
  }
}

function layout(node) {
  const cards = new Map();
  for (const item of node.children ?? []) {
    const child = graph.definitions[item.definition];
    cards.set(item.name, {name: item.name, node: child, col: 1, downstream: [], incoming: 0});
  }
  for (const {from, to} of node.connections) {
    const source = cards.get(from.child);
    const target = cards.get(to.child);
    if (source && target && source.node.evaluation !== "clocked") {
      source.downstream.push(target);
      target.incoming++;
    }
  }
  const ready = Array.from(cards.values()).filter((card) => card.incoming === 0);
  for (let i = 0; i < ready.length; ++i) {
    const source = ready[i];
    for (const target of source.downstream) {
      target.col = Math.max(target.col, source.col + 1);
      if (--target.incoming === 0) ready.push(target);
    }
  }
  const last = Math.max(0, ...Array.from(cards.values(), (card) => card.col));
  const input = {name: "Graph inputs", node: {inputs: [], outputs: node.inputs}, col: 0, boundary: true};
  const output = {name: "Graph outputs", node: {inputs: node.outputs, outputs: []}, col: last + 1, boundary: true};
  const placed = [...cards.values()];
  if (node.inputs.length) placed.push(input);
  if (node.outputs.length) placed.push(output);
  const columns = new Map();
  let width = 0;
  let height = 0;
  const first = node.inputs.length ? 0 : placed.length ? Math.min(...placed.map((card) => card.col)) : 0;
  for (const card of placed) {
    card.x = 22 + (card.col - first) * 255;
    card.y = columns.get(card.col) ?? 26;
    const ports = Math.max(card.node.inputs.length, card.node.outputs.length);
    columns.set(card.col, card.y + 70 + ports * portHeight + 21);
    width = Math.max(width, card.x + cardWidth + 25);
    height = Math.max(height, columns.get(card.col));
  }
  return {cards, placed, input, output, width, height};
}

function portPoint(card, port, direction) {
  const index = card.node[direction].findIndex((entry) => entry.name === port);
  return [card.x + (direction === "outputs" ? cardWidth : 0), card.y + portOrigin + index * portHeight];
}

function edgePath([x1, y1], [x2, y2]) {
  const reach = Math.max(24, (x2 - x1) * 0.48);
  return `M ${x1} ${y1} C ${x1 + reach} ${y1}, ${x2 - reach} ${y2}, ${x2} ${y2}`;
}

function renderEdges(node, positions) {
  const layer = svg("svg", {width: positions.width, height: positions.height, "aria-hidden": "true"});
  layer.classList.add("wiring");
  const defs = svg("defs", {});
  const marker = svg("marker", {id: "arrow", markerWidth: 7, markerHeight: 7, refX: 6, refY: 3, orient: "auto"});
  marker.append(svg("path", {d: "M 0 0 L 6 3 L 0 6 z", class: "arrow"}));
  defs.append(marker);
  layer.append(defs);
  for (const {from, to} of node.connections) {
    const source = from.child ? positions.cards.get(from.child) : positions.input;
    const target = to.child ? positions.cards.get(to.child) : positions.output;
    const edge = svg("path", {
      d: edgePath(portPoint(source, from.port, "outputs"), portPoint(target, to.port, "inputs")),
      class: "wire", "marker-end": "url(#arrow)",
    });
    edge.dataset.source = from.child;
    edge.dataset.target = to.child;
    layer.append(edge);
  }
  return layer;
}

function setSelected(name) {
  selected = name;
  for (const card of stage.querySelectorAll("[data-instance]")) {
    card.setAttribute("aria-pressed", String(card.dataset.instance === name));
  }
  for (const wire of stage.querySelectorAll(".wire")) {
    wire.classList.toggle("wire-active", name !== null && (wire.dataset.source === name || wire.dataset.target === name));
  }
  renderDetails(lookup(path));
}

function cardElement(card) {
  const box = element("div", card.boundary ? "node boundary" : "node");
  box.style.left = card.x + "px";
  box.style.top = card.y + "px";
  const title = element("div", "node-title");
  const names = element("div");
  names.append(element("strong", "", card.name));
  if (!card.boundary) {
    if (card.node.name !== card.name) names.append(element("small", "", card.node.name));
    title.append(names, element("span", "drill", "›"));
    box.dataset.instance = card.name;
    box.setAttribute("role", "button");
    box.setAttribute("aria-label", card.name + " — " + card.node.name);
    box.setAttribute("aria-pressed", "false");
    box.tabIndex = 0;
    box.addEventListener("click", () => setSelected(card.name));
    box.addEventListener("dblclick", () => go([...path, card.name]));
    box.addEventListener("keydown", (event) => {
      if (event.key === "Enter") go([...path, card.name]);
      if (event.key === " ") {
        event.preventDefault();
        setSelected(card.name);
      }
    });
  } else {
    title.append(names);
  }
  const ports = element("div", "node-ports");
  for (const direction of ["inputs", "outputs"]) {
    const list = element("ul", "node-port-list " + direction);
    for (const port of card.node[direction]) {
      const item = element("li", "", port.name);
      item.title = port.name + " (" + port.type + ")";
      list.append(item);
    }
    ports.append(list);
  }
  box.append(title, ports);
  return box;
}

function applyTransform() {
  stage.style.transform = `translate(${view.x}px, ${view.y}px) scale(${view.scale})`;
  byId("zoom").textContent = Math.round(100 * view.scale) + "%";
}

function fit() {
  if (!view.width || !view.height) return;
  const {clientWidth: width, clientHeight: height} = viewport;
  view.scale = Math.max(0.08, Math.min(1.1, (width - 26) / view.width, (height - 34) / view.height));
  view.x = (width - view.width * view.scale) / 2;
  view.y = (height - view.height * view.scale) / 2;
  applyTransform();
}

function zoomBy(factor, x = viewport.clientWidth / 2, y = viewport.clientHeight / 2) {
  const next = Math.max(0.08, Math.min(3, view.scale * factor));
  view.x = x - (x - view.x) * next / view.scale;
  view.y = y - (y - view.y) * next / view.scale;
  view.scale = next;
  applyTransform();
}

function render() {
  const node = lookup(path);
  const positions = layout(node);
  renderTree();
  renderBreadcrumbs(node);
  stage.replaceChildren(renderEdges(node, positions), ...positions.placed.map(cardElement));
  view.width = positions.width;
  view.height = positions.height;
  status.hidden = positions.placed.length > 0;
  status.textContent = "This block has no children or ports.";
  renderDetails(node);
  fit();
}

let drag;
viewport.addEventListener("pointerdown", (event) => {
  if (event.button !== 0 || event.target.closest(".node")) return;
  drag = {id: event.pointerId, x: event.clientX - view.x, y: event.clientY - view.y};
  viewport.setPointerCapture(event.pointerId);
  viewport.classList.add("dragging");
});
viewport.addEventListener("pointermove", (event) => {
  if (drag?.id !== event.pointerId) return;
  view.x = event.clientX - drag.x;
  view.y = event.clientY - drag.y;
  applyTransform();
});
viewport.addEventListener("lostpointercapture", () => {
  drag = undefined;
  viewport.classList.remove("dragging");
});
viewport.addEventListener("wheel", (event) => {
  event.preventDefault();
  const rect = viewport.getBoundingClientRect();
  zoomBy(Math.exp(-event.deltaY * 0.002), event.clientX - rect.left, event.clientY - rect.top);
}, {passive: false});
byId("zoom-in").addEventListener("click", () => zoomBy(1.25));
byId("zoom-out").addEventListener("click", () => zoomBy(0.8));
byId("fit").addEventListener("click", fit);
search.addEventListener("input", () => graph && renderTree());
search.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && search.value.trim()) tree.querySelector(".tree-name")?.click();
});
document.addEventListener("keydown", (event) => {
  if (event.key === "/" && !editor.dialog.open && !event.target.closest("input, textarea, [contenteditable]")) {
    event.preventDefault();
    search.focus();
  }
});
window.addEventListener("hashchange", () => graph && selectPath(readPath()));
window.addEventListener("resize", fit);

try {
  const response = await fetch("/api/graph");
  if (!response.ok) throw new Error("The graph request failed.");
  graph = await response.json();
  selectPath(readPath());
} catch (error) {
  status.textContent = "Unable to load the graph. " + error.message;
}
