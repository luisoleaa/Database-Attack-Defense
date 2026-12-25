"use strict";

// Draws the cluster and forwards clicks. All behaviour lives in the C++ code.

const $ = (id) => document.getElementById(id);
const SVG = "http://www.w3.org/2000/svg";
const SPEEDS = [3, 8, 16, 32, 80]; // Rounds per second.
const PHASES = ["Faults are on", "Faults are over. Recovering", "Calm again. Clients keep checking", "Finished"];
const CENTER = { x: 200, y: 190 };
const calm = matchMedia("(prefers-reduced-motion: reduce)").matches;

let api = null;
let state = null;
let paused = false;
let pending = 0; // Rounds owed since the last frame, including a fraction.
let cutMask = 0;
let story = null;
let chaosSeed = null;

const termColor = (term) => `var(--t${term % 6})`;

// ------------------------------------------------------------ Drawing

const home = (id) => {
  const angle = ((id - 1) * 72 - 90) * (Math.PI / 180);
  return { x: CENTER.x + 138 * Math.cos(angle), y: CENTER.y + 138 * Math.sin(angle) };
};

function add(parent, tag, attributes = {}, text = "") {
  const element = document.createElementNS(SVG, tag);
  for (const [name, value] of Object.entries(attributes)) element.setAttribute(name, value);
  if (text) element.textContent = text;
  parent.append(element);
  return element;
}

const links = [];
const nodes = [];
let messageLayer = null;

function buildRing() {
  const ring = $("ring");
  for (let a = 1; a <= 5; a++) {
    for (let b = a + 1; b <= 5; b++) {
      const from = home(a), to = home(b);
      links.push({ a, b, line: add(ring, "line", { x1: from.x, y1: from.y, x2: to.x, y2: to.y }) });
    }
  }
  messageLayer = add(ring, "g");
  for (let id = 1; id <= 5; id++) {
    const { x, y } = home(id);
    const group = add(ring, "g", { transform: `translate(${x} ${y})`, role: "button", tabindex: "0" });
    add(group, "circle", { r: 36 });
    add(group, "text", { class: "number", y: 2 }, String(id));
    const inside = add(group, "text", { class: "inside", y: 19 });
    group.addEventListener("click", () => tapNode(id));
    group.addEventListener("keydown", (event) => {
      if (event.key === "Enter" || event.key === " ") {
        event.preventDefault();
        tapNode(id);
      }
    });
    nodes.push({ id, group, inside });
  }
}

const connected = (a, b) => state.cut.includes(a) === state.cut.includes(b);

function drawMessages(fraction) {
  const now = state.round + fraction;
  const dots = [];
  for (const message of state.messages) {
    const progress = (now - message.sent) / (message.arrives - message.sent);
    if (progress < 0 || progress > 1) continue;
    if (!message.connected && progress > 0.5) continue; // Stopped by the cut.
    const from = home(message.from), to = home(message.to);
    const dot = document.createElementNS(SVG, "circle");
    // Offset to one side, so the two directions of a link do not overlap.
    const length = Math.hypot(to.x - from.x, to.y - from.y);
    const side = { x: (-(to.y - from.y) / length) * 5, y: ((to.x - from.x) / length) * 5 };
    dot.setAttribute("cx", from.x + (to.x - from.x) * progress + side.x);
    dot.setAttribute("cy", from.y + (to.y - from.y) * progress + side.y);
    dot.setAttribute("r", { entries: 8, "vote-request": 6, vote: 6, refusal: 5 }[message.kind] ?? 3.5);
    dot.setAttribute("class", "message");
    dot.setAttribute("fill", termColor(message.term));
    dots.push(dot);
  }
  messageLayer.replaceChildren(...dots);
}

function drawNodes() {
  const cutTap = !state.replay && tapMode() === "cut";
  for (const { id, group, inside } of nodes) {
    const node = state.nodes[id - 1];
    const label = node.up ? { leader: "leader", candidate: "asking", follower: `term ${node.term}` }[node.role] : "crashed";
    group.setAttribute("class", `node ${node.role}`);
    group.style.setProperty("--term", termColor(node.term));
    inside.textContent = label;
    const action = cutTap ? "Cut off or reconnect" : node.up ? "Crash" : "Restart";
    group.setAttribute("aria-label", `Node ${id}, ${node.role}, term ${node.term}. ${state.replay ? "" : action}`);
    group.setAttribute("aria-disabled", String(state.replay));
  }
  for (const { a, b, line } of links) line.setAttribute("class", connected(a, b) ? "link" : "link broken");
}

function drawLogs() {
  const rows = [];
  const header = document.createElement("div");
  header.className = "log";
  header.append(document.createElement("span"));
  for (let i = 0; i < 12; i++) {
    const index = document.createElement("span");
    index.className = "index";
    index.textContent = state.firstShown + i;
    header.append(index);
  }
  rows.push(header);
  for (const node of state.nodes) {
    const row = document.createElement("div");
    row.className = node.up ? "log" : "log down";
    const name = document.createElement("span");
    name.className = "name";
    name.textContent = `Node ${node.id}`;
    const role = document.createElement("small");
    role.textContent = node.up ? node.role : "crashed";
    name.append(role);
    row.append(name);
    for (const entry of node.log) {
      const cell = document.createElement("span");
      const committed = entry.index <= node.commit;
      cell.className = committed ? "cell committed" : "cell";
      cell.style.setProperty("--term", termColor(entry.term));
      cell.textContent = entry.text;
      cell.title = `Entry ${entry.index}: ${entry.text}, term ${entry.term}, ${committed ? "committed" : "not known to be committed"}`;
      const term = document.createElement("small");
      term.textContent = `term ${entry.term}`;
      cell.append(term);
      row.append(cell);
    }
    rows.push(row);
  }
  const box = $("logs");
  const scroll = box.scrollLeft;
  box.replaceChildren(...rows);
  box.scrollLeft = scroll;
}

function answerText(request, newest) {
  if (!request.done && state.replay) return "no answer yet";
  if (!request.done) return newest ? "waiting" : "gave up, result unknown";
  if (request.read) return request.ok ? `answer: ${request.value}` : "answer: not found";
  return request.ok ? "saved" : "no change";
}

function drawRequests() {
  const items = state.requests.map((request, i) => {
    const item = document.createElement("li");
    const answer = document.createElement("span");
    answer.textContent = answerText(request, i === 0);
    if (request.done) answer.className = "done";
    item.append(request.text, answer);
    return item;
  });
  if (items.length === 0) {
    const item = document.createElement("li");
    item.textContent = "Nothing yet. Write a key to start.";
    items.push(item);
  }
  $("requests").replaceChildren(...items);
}

// The leader that can really commit: it reaches a majority. An isolated one cannot.
function workingLeader() {
  return state.nodes
    .filter((node) => node.up && node.role === "leader")
    .filter((node) => state.nodes.filter((other) => other.up && connected(node.id, other.id)).length >= 3)
    .sort((a, b) => b.term - a.term)[0];
}

function canHaveLeader() {
  return [true, false].some((side) => state.nodes.filter((n) => n.up && state.cut.includes(n.id) === side).length >= 3);
}

function setStatus(text, tone = "") {
  const status = $("status");
  if (status.textContent !== text) status.textContent = text;
  status.className = `status ${tone}`;
}

function drawStatus() {
  if (state.failure) {
    setStatus(`A safety rule was broken: ${state.failure}`, "bad");
  } else if (state.replay && state.phase === 3) {
    setStatus(`Seed ${chaosSeed} passed. ${state.crashes} crashes, ${state.committed} entries committed, none lost. ` +
      `The checker accepted all ${state.answered} answers clients got.`, "good");
  } else if (state.replay) {
    setStatus(`Seed ${chaosSeed}. ${PHASES[state.phase]}. ${state.crashes} crashes, ${state.committed} entries committed.`);
  } else if (workingLeader()) {
    setStatus(`Node ${workingLeader().id} leads, in term ${workingLeader().term}. Writes work.`);
  } else if (canHaveLeader()) {
    setStatus("No working leader. The nodes are waiting, then will hold an election.");
  } else {
    setStatus("No majority. The database refuses to answer rather than risk being wrong.", "bad");
  }
}

function refresh() {
  state = JSON.parse(api.state());
  drawNodes();
  drawLogs();
  drawRequests();
  drawStatus();
}

function drawControls() {
  const replay = chaosSeed !== null;
  $("ring").classList.toggle("locked", replay || story !== null);
  $("play-controls").hidden = replay || story !== null;
  $("leave-chaos").hidden = !replay;
  $("share").hidden = !replay;
  $("pause").textContent = paused ? "Play" : "Pause";
  $("step").disabled = !paused;
}

// ------------------------------------------------------------ Time

let lastFrame = 0;
function frame(time) {
  const elapsed = Math.min((time - lastFrame) / 1000, 0.1);
  lastFrame = time;
  if (!paused) {
    pending += elapsed * SPEEDS[$("speed").value];
    let changed = false;
    while (pending >= 1) {
      api.step();
      pending -= 1;
      changed = true;
    }
    if (changed) {
      refresh();
      checkStory();
    }
  }
  drawMessages(calm ? 0 : pending);
  requestAnimationFrame(frame);
}

function setPaused(value) {
  paused = value;
  drawControls();
}

// ------------------------------------------------------------ Actions

const tapMode = () => document.querySelector("input[name=tap]:checked").value;

function cut(mask) {
  cutMask = mask;
  api.partition(mask);
}

function tapNode(id) {
  if (state.replay || story) return;
  if (tapMode() === "cut") {
    cut(cutMask ^ (1 << id));
  } else if (state.nodes[id - 1].up) {
    api.crash(id);
  } else {
    api.restart(id);
  }
  refresh();
}

function repair() {
  cut(0);
  for (const node of state.nodes) api.restart(node.id);
}

function play(seed) {
  chaosSeed = null;
  pending = 0;
  api.play(seed);
  cut(0);
  history.replaceState(null, "", location.pathname + location.search);
  setPaused(false);
  refresh();
}

function runChaos(seed) {
  endStory();
  chaosSeed = seed;
  pending = 0;
  cutMask = 0;
  $("seed").value = seed;
  api.replay(seed);
  history.replaceState(null, "", `#seed=${seed}`);
  setPaused(false);
  refresh();
}

function seedFromLink() {
  const match = /^#seed=(\d{1,10})$/.exec(location.hash);
  return match && Number(match[1]) <= 0xffffffff ? Number(match[1]) : null;
}

// ------------------------------------------------------------ Stories

const leaderId = () => workingLeader()?.id;
const saved = () => state.requests[0]?.done === true;
const others = (id) => [1, 2, 3, 4, 5].filter((n) => n !== id);
const sameLogs = () => state.nodes.every((n) => n.up && n.size === state.nodes[0].size && n.commit === n.size);

// Each step runs `act`, shows `text`, and offers Next once `until` is true.
const STORIES = {
  kill: [
    { text: "Five nodes start up. None of them is in charge yet, so one will ask the others for votes.", until: () => leaderId() },
    { act: () => api.write("x", "1"), text: "We write x=1. The leader copies it to the others. Once three of five have it, the box turns solid: it is committed.", until: saved },
    { act: (memory) => { memory.old = leaderId(); api.crash(memory.old); }, text: "Now the leader crashes. The others notice the silence and hold an election. Each waits a random time first, so they rarely all ask at once.", until: () => leaderId() },
    { act: () => api.write("x", "2"), text: "There is a new leader, and it already has x=1. Two majorities of five always share a node, so no committed write is forgotten. We write x=2.", until: saved },
    { act: (memory) => api.restart(memory.old), text: "The old leader returns. It sees a higher term, becomes a follower, and copies what it missed.", until: sameLogs },
    { text: "All five match again, and nothing was lost." },
  ],
  isolate: [
    { text: "Waiting for the first leader.", until: () => leaderId() },
    { act: (memory) => { memory.old = leaderId(); cut(1 << memory.old); }, text: "We cut the leader off from everyone. It is still running and still believes it is in charge. The other four hold an election.", until: (memory) => leaderId() && leaderId() !== memory.old },
    { act: () => api.write("x", "new"), text: "Now two nodes think they lead. Only the new one can reach a majority, so only it can commit. We write x=new.", until: saved },
    { act: (memory) => { memory.size = state.nodes[memory.old - 1].size; }, text: "Look at the logs: the isolated node knows nothing about the new write. If a client asked it, it could never confirm an answer, so it stays silent instead of being wrong." },
    { act: () => cut(0), text: "We reconnect the network. The old leader sees the higher term, steps down and catches up.", until: sameLogs },
    { text: "One history, five copies. Two leaders never both committed anything." },
  ],
  majority: [
    { text: "Waiting for the first leader.", until: () => leaderId() },
    { act: () => api.write("x", "1"), text: "We write x=1 while everything is healthy.", until: saved },
    { act: (memory) => { memory.dead = others(leaderId()).slice(0, 3); memory.dead.slice(0, 2).forEach((id) => api.crash(id)); api.write("x", "2"); }, text: "Two nodes crash. Three of five are left, which is still a majority, so x=2 is saved.", until: saved },
    { act: (memory) => { api.crash(memory.dead[2]); api.write("x", "3"); memory.start = state.round; }, text: "A third node crashes and we write x=3. Two nodes cannot be sure they are not the ones cut off, so the write waits. Refusing is the correct behaviour.", until: (memory) => state.round > memory.start + 60 },
    { act: (memory) => api.restart(memory.dead[2]), text: "One node comes back. That makes three, so the cluster elects a leader if needed, and the waiting write goes through.", until: saved },
    { act: repair, text: "The last two return and catch up.", until: sameLogs },
    { text: "It stopped when it could not be sure, and it never gave a wrong answer." },
  ],
};

function startStory(name) {
  play(7);
  story = { steps: STORIES[name], index: -1, memory: {} };
  $("story").classList.add("open");
  nextStep();
  drawControls();
  $("story").scrollIntoView({ block: "nearest", behavior: calm ? "auto" : "smooth" });
}

function nextStep() {
  story.index += 1;
  const step = story.steps[story.index];
  if (!step) {
    endStory();
    return;
  }
  if (step.act) step.act(story.memory);
  setPaused(false);
  $("story-text").textContent = step.text;
  refresh();
  checkStory();
}

function checkStory() {
  if (!story) return;
  const step = story.steps[story.index];
  const ready = !step.until || Boolean(step.until(story.memory));
  const last = story.index === story.steps.length - 1;
  $("story-next").disabled = !ready;
  $("story-next").textContent = !ready ? "Watch" : last ? "Done" : "Next";
}

function endStory() {
  story = null;
  $("story").classList.remove("open");
  if (api) drawControls();
}

// ------------------------------------------------------------ Start

function connectControls() {
  $("pause").addEventListener("click", () => setPaused(!paused));
  $("step").addEventListener("click", () => { api.step(); refresh(); checkStory(); });
  $("repair").addEventListener("click", () => { repair(); refresh(); });
  $("write").addEventListener("submit", (event) => {
    event.preventDefault();
    api.write($("key").value, $("value").value);
    const next = Number($("value").value) + 1;
    if (Number.isSafeInteger(next)) $("value").value = next; // So the next write differs.
    refresh();
  });
  $("read").addEventListener("click", () => {
    if ($("key").reportValidity()) api.read($("key").value);
    refresh();
  });
  document.querySelectorAll("input[name=tap]").forEach((input) => input.addEventListener("change", drawNodes));
  document.querySelectorAll("[data-story]").forEach((button) => button.addEventListener("click", () => startStory(button.dataset.story)));
  $("story-next").addEventListener("click", nextStep);
  $("story-exit").addEventListener("click", endStory);
  $("chaos").addEventListener("click", () => { if ($("seed").value !== "" && $("seed").reportValidity()) runChaos(Number($("seed").value)); });
  $("random-chaos").addEventListener("click", () => runChaos(Math.floor(Math.random() * 100000)));
  $("leave-chaos").addEventListener("click", () => play(1));
  $("share").addEventListener("click", async () => {
    let label = "Copied";
    try { await navigator.clipboard.writeText(location.href); } catch { label = "Copy it from the address bar"; }
    $("share").textContent = label;
    setTimeout(() => { $("share").textContent = "Copy link"; }, 2000);
  });
  addEventListener("hashchange", () => { const seed = seedFromLink(); if (seed !== null) runChaos(seed); });
}

// cluster.js, made by Emscripten, calls this once the C++ code is ready.
var Module = {
  onRuntimeInitialized() {
    const wrap = (name, types = [], result = null) => Module.cwrap(`demo_${name}`, result, types);
    api = {
      play: wrap("play", ["number"]), replay: wrap("replay", ["number"]), step: wrap("step"),
      crash: wrap("crash", ["number"]), restart: wrap("restart", ["number"]), partition: wrap("partition", ["number"]),
      write: wrap("write", ["string", "string"]), read: wrap("read", ["string"]), state: wrap("state", [], "string"),
    };
    buildRing();
    connectControls();
    const seed = seedFromLink();
    if (seed !== null) runChaos(seed); else play(1);
    requestAnimationFrame((time) => { lastFrame = time; frame(time); });
  },
  onAbort() { setStatus("The demo could not start in this browser. Try a recent version of Chrome, Firefox or Safari.", "bad"); },
};
