// Smart Wardrobe frontend.
// Communicates with the native C++ HTTP server (or relative origin when hosted by it).
const API_BASE =
  (window.location.protocol === "http:" || window.location.protocol === "https:") &&
  window.location.port !== "5500"
    ? window.location.origin
    : "http://localhost:18080";

// Controlled values (must match the backend's accepted values)
const SUBTYPES = {
  Top: ["T-Shirt", "Shirt", "Hoodie", "Sweater"],
  Bottom: ["Jeans", "Cargo", "Trousers", "Sweatpants"],
  Shoes: ["Sneakers", "Boots", "Formal Shoes"],
};
const COLORS = {
  Black: "#1c1f24", White: "#f7f7f4", Grey: "#9a9fa8", Beige: "#d9c9a8", Brown: "#7a5232",
  "Light Blue": "#9ec5ea", Blue: "#2f6fd0", Navy: "#1d2d5c", Red: "#c8372d", Green: "#3d8a52",
};
const SEASONS = ["All Season", "Summer", "Winter", "Monsoon"];
const ALL_SUBTYPES = Object.values(SUBTYPES).flat();
const MAX_IMAGE_BYTES = 5 * 1024 * 1024;
const ALLOWED_MIME = new Set(["image/jpeg", "image/png", "image/webp"]);

let occasions = ["Casual", "Smart Casual", "Formal", "Active", "Party"];
let items = [];
let savedOutfits = [];
let boards = [];
let activeBoardId = null;
let editingId = null;
let editingOutfitId = null;
let pendingFrontFile = null;
let pendingBackFile = null;
let clearExistingFront = false;
let clearExistingBack = false;
let currentFrontPreviewUrl = null;
let currentBackPreviewUrl = null;
let aiConfigured = false;
let ratingsMap = {};
let pinterestStatus = { configured: false, connected: false, redirectUri: "", sandbox: false };
let pinterestBoards = [];
let pinterestBoardsLoaded = false;
let archiveDataLoaded = false;
let archiveLoadFailed = false;
let pinterestStatusLoaded = false;
let currentView = "dashboard";
let updateArchiveStageScroll = () => {};
let lastGeneratedOutfitMeta = null;
let outfitWhyCounter = 0;
let selectedPinterestBoardId = "";
let selectedBoardPins = [];
let archiveRailSelectionIds = null;

const $ = (s) => document.querySelector(s);
const h = (tag, props = {}, ...kids) => {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k === "class") el.className = v;
    else if (k.startsWith("on")) el.addEventListener(k.slice(2), v);
    else if (v !== false && v != null) el.setAttribute(k, v);
  }
  el.append(...kids.flat().filter((k) => k != null && k !== false));
  return el;
};
const fill = (sel, opts, first) => {
  const prev = sel.value;
  sel.replaceChildren(
    ...(first !== undefined ? [h("option", { value: "" }, first)] : []),
    ...opts.map((o) => h("option", { value: o }, o))
  );
  if (prev && [...sel.options].some((opt) => opt.value === prev)) {
    sel.value = prev;
  }
};

// ---------- API ----------
async function api(path, opts = {}) {
  const isFormData = typeof FormData !== "undefined" && opts.body instanceof FormData;
  const headers = isFormData ? (opts.headers || {}) : { "Content-Type": "application/json", ...(opts.headers || {}) };
  let res;
  try {
    res = await fetch(API_BASE + path, { ...opts, headers });
  } catch {
    throw new Error("Cannot reach the backend. Check that the C++ server is running.");
  }
  let data = null;
  try { data = await res.json(); } catch { /* empty body */ }
  if (!res.ok) throw new Error((data && data.error) || `Request failed (${res.status}).`);
  return data;
}

const toList = (v) => (Array.isArray(v) ? v : String(v || "").split("|").filter(Boolean));
const normalizeItem = (c) => ({
  id: c.id,
  type: c.type,
  subtype: c.subtype,
  color: c.color,
  material: c.material || "",
  occasions: toList(c.occasions ?? c.occasion),
  seasons: toList(c.seasons ?? c.season),
  imagePath: c.frontImagePath || c.imagePath || "",
  imageUrl: c.frontImageUrl || c.imageUrl || "",
  frontImagePath: c.frontImagePath || c.imagePath || "",
  frontImageUrl: c.frontImageUrl || c.imageUrl || "",
  backImagePath: c.backImagePath || "",
  backImageUrl: c.backImageUrl || "",
  favorite: Boolean(c.favorite),
});

async function loadItems() {
  const d = await api("/api/clothes");
  items = (Array.isArray(d) ? d : d.clothes || d.items || []).map(normalizeItem);
  renderGenerateAnchorPicker();
}

async function loadOccasions() {
  const d = await api("/api/occasions");
  if (Array.isArray(d.occasions) && d.occasions.length) {
    occasions = d.occasions;
  }
  syncOccasionControls();
}

async function loadSavedOutfits() {
  const occFilter = $("#so-filter-occasion") ? $("#so-filter-occasion").value : "";
  const qs = occFilter ? `?occasion=${encodeURIComponent(occFilter)}` : "";
  const d = await api("/api/outfits" + qs);
  savedOutfits = Array.isArray(d.outfits) ? d.outfits : [];
}

async function loadBoards() {
  const d = await api("/api/boards");
  boards = Array.isArray(d.boards) ? d.boards : [];
}

async function loadRatings() {
  try {
    const d = await api("/api/outfits/ratings");
    ratingsMap = (d && d.ratings && typeof d.ratings === "object") ? d.ratings : {};
  } catch {
    ratingsMap = {};
  }
}

function makeOutfitKeyFromIds(ids) {
  const uniq = [...new Set(ids.filter((n) => Number.isInteger(n) && n > 0))].sort((a, b) => a - b);
  return uniq.join("|");
}

async function loadAiStatus() {
  try {
    const d = await api("/api/ai/status");
    aiConfigured = Boolean(d.configured);
    const label = aiConfigured ? `Gemini ready (${d.model || "flash"})` : "GEMINI_API_KEY not set";
    const cls = "badge " + (aiConfigured ? "ok" : "warn");
    ["#ai-badge", "#ai-badge-outfits"].forEach((id) => {
      const el = $(id);
      if (el) {
        el.textContent = label;
        el.className = cls;
      }
    });
  } catch {
    aiConfigured = false;
  }
}

async function loadPinterestStatus({ fetchBoards = false } = {}) {
  try {
    pinterestStatus = await api("/api/pinterest/status");
    pinterestStatusLoaded = true;
  } catch {
    pinterestStatus = { configured: false, connected: false, redirectUri: "", sandbox: false };
    pinterestStatusLoaded = false;
  }
  renderPinterestStatus();
  if (pinterestStatus.connected) {
    if (fetchBoards) {
      await loadPinterestBoards();
    }
  } else {
    pinterestBoards = [];
    pinterestBoardsLoaded = false;
    selectedPinterestBoardId = "";
    selectedBoardPins = [];
    renderPinterestBoardsSelect();
    renderPinPreview();
  }
  if (currentView === "dashboard") {
    renderArchiveDestinationDetails();
  }
}

function renderPinterestStatus() {
  const badge = $("#pin-badge");
  const setupHelp = $("#pin-setup-help");
  const redirectEl = $("#pin-redirect-uri");
  const connectBtn = $("#pin-connect-btn");
  const refreshBtn = $("#pin-refresh-btn");
  const disconnectBtn = $("#pin-disconnect-btn");
  const boardControls = $("#pin-board-controls");

  if (badge) {
    if (redirectEl) redirectEl.textContent = pinterestStatus.redirectUri || "http://localhost:18080/api/pinterest/callback";

    if (!pinterestStatus.configured) {
      badge.textContent = "Not configured";
      badge.className = "badge warn";
      setupHelp.hidden = false;
      connectBtn.hidden = true;
      refreshBtn.hidden = true;
      disconnectBtn.hidden = true;
      boardControls.hidden = true;
    } else if (!pinterestStatus.connected) {
      setupHelp.hidden = true;
      badge.textContent = pinterestStatus.sandbox ? "Sandbox ready (not connected)" : "Not connected";
      badge.className = "badge warn";
      connectBtn.hidden = false;
      refreshBtn.hidden = true;
      disconnectBtn.hidden = true;
      boardControls.hidden = true;
    } else {
      setupHelp.hidden = true;
      badge.textContent = pinterestStatus.sandbox ? "Connected (Sandbox)" : "Connected";
      badge.className = "badge ok";
      connectBtn.hidden = true;
      refreshBtn.hidden = !pinterestStatus.hasRefreshToken;
      disconnectBtn.hidden = false;
      boardControls.hidden = false;
    }
  }

  renderBoardsPinterestPanel();
}

function renderBoardsPinterestPanel() {
  const bBadge = $("#boards-pin-badge");
  const bSummary = $("#boards-pin-summary");
  const bHelp = $("#boards-pin-setup-help");
  const bConnect = $("#boards-pin-connect-btn");
  const bLoad = $("#boards-pin-load-btn");
  const bRefresh = $("#boards-pin-refresh-btn");
  const bDisconnect = $("#boards-pin-disconnect-btn");
  const bUse = $("#boards-pin-use-btn");
  const bControls = $("#boards-pin-controls");
  if (!bBadge) return;

  if (!pinterestStatus.configured) {
    bBadge.textContent = "Not configured";
    bBadge.className = "badge warn";
    if (bSummary) bSummary.textContent = "Pinterest OAuth credentials are not configured on the server.";
    if (bHelp) bHelp.hidden = false;
    bConnect.hidden = true;
    bLoad.hidden = true;
    bRefresh.hidden = true;
    bDisconnect.hidden = true;
    bUse.hidden = true;
    bControls.hidden = true;
    return;
  }

  if (bHelp) bHelp.hidden = true;
  if (!pinterestStatus.connected) {
    bBadge.textContent = pinterestStatus.sandbox ? "Sandbox ready (not connected)" : "Not connected";
    bBadge.className = "badge warn";
    if (bSummary) bSummary.textContent = "Connect your Pinterest account to select a board for Gemini outfit inspiration.";
    bConnect.hidden = false;
    bLoad.hidden = true;
    bRefresh.hidden = true;
    bDisconnect.hidden = true;
    bUse.hidden = true;
    bControls.hidden = true;
    return;
  }

  bBadge.textContent = pinterestStatus.sandbox ? "Connected (Sandbox)" : "Connected";
  bBadge.className = "badge ok";
  bConnect.hidden = true;
  bLoad.hidden = false;
  bLoad.textContent = pinterestBoardsLoaded ? "Reload Pinterest boards" : "Load Pinterest boards";
  bRefresh.hidden = !pinterestStatus.hasRefreshToken;
  bDisconnect.hidden = false;
  bControls.hidden = !pinterestBoardsLoaded;
  bUse.hidden = !selectedPinterestBoardId;

  const selectedBoard = pinterestBoards.find((b) => b.id === selectedPinterestBoardId);
  if (bSummary) {
    if (!pinterestBoardsLoaded) {
      bSummary.textContent = "Connected. Click \"Load Pinterest boards\" to choose a board for outfit generation.";
    } else if (selectedBoard) {
      bSummary.textContent = `Selected for Outfits: ${selectedBoard.name} (${selectedBoard.pinCount || 0} Pins).`;
    } else {
      bSummary.textContent = pinterestBoards.length
        ? "Select a Pinterest board below to use it in Outfits."
        : "Connected, but no Pinterest boards were returned.";
    }
  }
}

function renderPinterestBoardsSelect() {
  const selects = [$("#pin-board-select"), $("#boards-pin-select")].filter(Boolean);
  if (!selects.length) return;

  if (!pinterestBoards.length) {
    selectedPinterestBoardId = "";
    selects.forEach((sel) => sel.replaceChildren(h("option", { value: "" }, "No Pinterest boards found")));
    renderBoardsPinterestPanel();
    return;
  }

  if (!selectedPinterestBoardId || !pinterestBoards.some((b) => b.id === selectedPinterestBoardId)) {
    selectedPinterestBoardId = pinterestBoards[0].id;
  }

  selects.forEach((sel) => {
    sel.replaceChildren(
      h("option", { value: "" }, "Select a Pinterest board..."),
      ...pinterestBoards.map((b) =>
        h("option", { value: b.id }, `${b.name} (${b.pinCount || 0} Pins)`)
      )
    );
    sel.value = selectedPinterestBoardId;
  });

  renderBoardsPinterestPanel();
}

function renderPinPreview(accessSummary = null) {
  const summaryEl = $("#pin-access-summary");
  const stripEl = $("#pin-preview-strip");
  if (!summaryEl || !stripEl) return;

  if (!selectedPinterestBoardId || !pinterestStatus.connected) {
    summaryEl.textContent = "";
    stripEl.hidden = true;
    stripEl.replaceChildren();
    return;
  }

  if (accessSummary) {
    summaryEl.textContent =
      `Loaded ${accessSummary.totalPins} Pins (${accessSummary.pinsWithImages} with images; up to ${accessSummary.maxImagesSentToGemini} Pin images within payload limits + Pin text sent to Gemini).`;
  } else if (selectedBoardPins.length) {
    const withImgs = selectedBoardPins.filter((p) => p.imageUrl).length;
    summaryEl.textContent = `Loaded ${selectedBoardPins.length} Pins (${withImgs} with images).`;
  } else {
    summaryEl.textContent = "No Pins found on this board.";
  }

  if (!selectedBoardPins.length) {
    stripEl.hidden = true;
    stripEl.replaceChildren();
    return;
  }

  stripEl.hidden = false;
  stripEl.replaceChildren(
    ...selectedBoardPins.slice(0, 12).map((p) =>
      h(
        "div",
        { class: "pin-chip", title: p.title || p.description || p.altText || p.id },
        p.imageUrl
          ? h("img", { src: p.imageUrl, alt: p.altText || p.title || "Pin" })
          : h("div", { class: "strip mini" }, h("i", { style: `background:${p.dominantColor || "#ccd2da"}` })),
        h("div", { class: "pin-cap" }, p.title || p.altText || p.description || `Pin ${p.id}`)
      )
    )
  );
}

async function loadPinterestBoards() {
  showError("#r-error", "");
  try {
    const d = await api("/api/pinterest/boards");
    pinterestBoards = Array.isArray(d.boards) ? d.boards : [];
    pinterestBoardsLoaded = true;
    renderPinterestBoardsSelect();
    if (selectedPinterestBoardId) {
      await loadSelectedBoardPins();
    } else {
      selectedBoardPins = [];
      renderPinPreview();
    }
  } catch (e) {
    showError("#r-error", e.message);
  }
}

async function loadSelectedBoardPins() {
  if (!selectedPinterestBoardId) {
    selectedBoardPins = [];
    renderPinPreview();
    return;
  }
  const summaryEl = $("#pin-access-summary");
  if (summaryEl) summaryEl.textContent = "Loading Pins from Pinterest...";
  try {
    const d = await api(`/api/pinterest/boards/${encodeURIComponent(selectedPinterestBoardId)}/pins`);
    selectedBoardPins = Array.isArray(d.pins) ? d.pins : [];
    renderPinPreview(d.accessSummary || null);
  } catch (e) {
    selectedBoardPins = [];
    renderPinPreview();
    showError("#r-error", e.message);
  }
}

async function connectPinterest() {
  showError("#r-error", "");
  try {
    const d = await api("/api/pinterest/auth-url");
    const authUrl = d && d.authUrl;
    if (!authUrl) throw new Error("Server did not return a Pinterest authorization URL.");
    const popup = window.open(authUrl, "pinterest_oauth", "width=640,height=740");
    if (!popup) {
      window.location.href = authUrl;
    }
  } catch (e) {
    showError("#r-error", e.message);
  }
}

async function refreshPinterestToken() {
  showError("#r-error", "");
  try {
    await api("/api/pinterest/refresh", { method: "POST" });
    await loadPinterestStatus();
    toast("Pinterest token refreshed");
  } catch (e) {
    showError("#r-error", e.message);
  }
}

async function disconnectPinterest() {
  showError("#r-error", "");
  try {
    await api("/api/pinterest/disconnect", { method: "POST" });
    await loadPinterestStatus();
    toast("Pinterest disconnected");
  } catch (e) {
    showError("#r-error", e.message);
  }
}

// ---------- helpers ----------
let toastTimer;
function toast(msg) {
  const t = $("#toast");
  t.textContent = msg;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), 3000);
}
function showError(id, msg) {
  const e = $(id);
  if (!e) return;
  e.textContent = msg || "";
  e.hidden = !msg;
}
function colorOf(text) {
  const names = Object.keys(COLORS).sort((a, b) => b.length - a.length);
  const hit = names.find((n) => String(text).toLowerCase().includes(n.toLowerCase()));
  return COLORS[hit] || "#ccd2da";
}
const strip = (...colors) => h("div", { class: "strip" }, colors.map((c) => h("i", { style: `background:${c}` })));
const itemName = (i) => `${i.color} ${i.subtype}`;

function validateImageFile(file) {
  if (!file) return null;
  if (!ALLOWED_MIME.has(file.type)) {
    return "Unsupported image format. Please choose a JPEG, PNG, or WebP file.";
  }
  if (file.size > MAX_IMAGE_BYTES) {
    return "Image exceeds the 5 MB size limit.";
  }
  return null;
}

function itemMediaElement(i) {
  const frontUrl = i.frontImageUrl || i.imageUrl || "";
  const backUrl = i.backImageUrl || "";
  const primaryUrl = frontUrl || backUrl;
  if (!primaryUrl) {
    return h("div", { class: "card-photo-unavailable" }, h("span", {}, "No front photo"));
  }

  let showingBack = !frontUrl && Boolean(backUrl);
  const img = h("img", {
    class: "card-photo",
    src: API_BASE + (showingBack ? backUrl : frontUrl),
    alt: `${itemName(i)} (${showingBack ? "back" : "front"})`,
  });
  img.addEventListener("error", () => {
    console.error("Failed loading garment photo:", img.src);
    wrap.replaceWith(h("div", { class: "card-photo-unavailable" }, h("span", {}, "Photo failed to load")));
  });

  const toggleBtn = (frontUrl && backUrl)
    ? h("button", {
        type: "button",
        class: "photo-toggle",
        onclick: () => {
          showingBack = !showingBack;
          img.src = API_BASE + (showingBack ? backUrl : frontUrl);
          img.alt = `${itemName(i)} (${showingBack ? "back" : "front"})`;
          toggleBtn.textContent = showingBack ? "Front view" : "Back view";
        },
      }, "Back view")
    : null;

  const wrap = h("div", { class: "card-media-wrap" }, img, toggleBtn);
  return wrap;
}

function syncOccasionControls() {
  fill($("#f-occasion"), occasions, "All occasions");
  fill($("#r-occasion"), occasions, "Any occasion");
  fill($("#so-filter-occasion"), occasions, "All occasions");
  const prevItemOcc = checked("occ");
  chips($("#i-occasions"), "occ", occasions);
  setChecked("occ", prevItemOcc);
  const prevOutfitOcc = checked("so-occ");
  chips($("#so-occasions"), "so-occ", occasions);
  setChecked("so-occ", prevOutfitOcc);
}

// ---------- navigation ----------
function show(view) {
  currentView = view;
  const isHome = view === "dashboard";
  const homeSection = $("#view-dashboard");
  const workspaceWrap = $("#workspace-wrap");
  if (homeSection) homeSection.hidden = !isHome;
  if (workspaceWrap) workspaceWrap.hidden = isHome;

  document.querySelectorAll("#workspace-wrap > section").forEach((s) => (s.hidden = s.id !== "view-" + view));
  document.querySelectorAll("#nav button").forEach((b) => {
    const active = b.dataset.view === view;
    b.classList.toggle("on", active);
    b.setAttribute("aria-current", active ? "page" : "false");
  });

  const rodStatus = $("#rod-status");
  const archiveBadge = $("#header-archive-count");
  const addBtn = $("#header-add-btn");
  const progressBar = $("#stage-progress");
  if (rodStatus && !isHome) {
    const viewLabels = {
      wardrobe: "01 · Wardrobe View",
      recommend: "02 · Outfits View",
      add: "03 · Add Clothes View",
      boards: "04 · Boards View",
    };
    rodStatus.textContent = viewLabels[view] || "Workspace View";
  }
  if (archiveBadge) {
    if (archiveDataLoaded) {
      archiveBadge.textContent = `${items.length} ${items.length === 1 ? "Piece" : "Pieces"} Archived`;
    } else if (archiveLoadFailed) {
      archiveBadge.textContent = "Archive offline";
    } else {
      archiveBadge.textContent = "Loading archive...";
    }
  }
  if (addBtn) {
    addBtn.setAttribute("aria-current", view === "add" ? "page" : "false");
  }
  if (progressBar) progressBar.hidden = false;

  updateWorkspaceFooterMeta(view);

  if (view !== "add") resetForm();
  if (isHome) {
    renderDashboard();
    window.scrollTo(0, 0);
    updateArchiveStageScroll();
  } else {
    window.scrollTo(0, 0);
    updateArchiveStageScroll();
  }
  if (view === "wardrobe") renderWardrobe();
  if (view === "recommend") {
    renderSavedOutfits();
    renderFavorites();
    renderOccasionsManager();
    if (pinterestStatus.connected && !pinterestBoardsLoaded) {
      loadPinterestBoards();
    }
  }
  if (view === "boards") {
    renderBoardsPinterestPanel();
    renderBoardsList();
    renderBoardDetail();
  }
}

function updateWorkspaceFooterMeta(view) {
  const archiveBadge = $("#header-archive-count");
  if (archiveBadge) {
    if (archiveDataLoaded) {
      archiveBadge.textContent = `${items.length} ${items.length === 1 ? "Piece" : "Pieces"} Archived`;
    } else if (archiveLoadFailed) {
      archiveBadge.textContent = "Archive offline";
    }
  }
  const el = $("#workspace-footer-meta");
  if (!el) return;
  if (!archiveDataLoaded && archiveLoadFailed) {
    el.textContent = "Backend offline";
    return;
  }
  if (!archiveDataLoaded) {
    el.textContent = "Loading archive...";
    return;
  }
  if (view === "wardrobe") {
    el.textContent = `${items.length} ${items.length === 1 ? "Piece" : "Pieces"} · 3 Categories`;
  } else if (view === "boards") {
    el.textContent = `${boards.length} Local ${boards.length === 1 ? "Board" : "Boards"}`;
  } else if (view === "recommend") {
    el.textContent = `${savedOutfits.length} Saved ${savedOutfits.length === 1 ? "Outfit" : "Outfits"}`;
  } else {
    el.textContent = `${items.length} ${items.length === 1 ? "Piece" : "Pieces"} Archived`;
  }
}

document.addEventListener("click", (e) => {
  const trigger = e.target.closest("[data-view], [data-go]");
  const v = trigger && trigger.dataset && (trigger.dataset.view || trigger.dataset.go);
  if (v) show(v);
});

function openPinterestBoardExperience() {
  show("recommend");
  showOutfitTab("generate");
  const box = $("#pinterest-box");
  if (box) {
    box.classList.add("is-highlighted");
    const reduced = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
    box.scrollIntoView({ behavior: reduced ? "auto" : "smooth", block: "start" });
    setTimeout(() => box.classList.remove("is-highlighted"), 2200);
    const focusTarget = pinterestStatus.connected
      ? $("#pin-board-select")
      : (pinterestStatus.configured ? $("#pin-connect-btn") : box);
    if (focusTarget && typeof focusTarget.focus === "function") {
      if (!focusTarget.hasAttribute("tabindex") && focusTarget === box) {
        box.setAttribute("tabindex", "-1");
      }
      focusTarget.focus({ preventScroll: true });
    }
  }
}

function showOutfitTab(tabName) {
  document.querySelectorAll(".tabs .tab").forEach((t) => t.classList.toggle("on", t.dataset.otab === tabName));
  ["generate", "saved", "occasions"].forEach((name) => {
    const el = $("#otab-" + name);
    if (el) el.hidden = name !== tabName;
  });
  if (tabName === "saved") {
    renderFavorites();
    loadSavedOutfits().then(renderSavedOutfits).catch((e) => toast(e.message));
  }
  if (tabName === "occasions") {
    renderOccasionsManager();
  }
}

// ---------- archive homepage (rotating rails + destinations) ----------
function sampleRandomItems(pool, limit) {
  const copy = [...pool];
  for (let i = copy.length - 1; i > 0; i--) {
    let randFloat;
    if (window.crypto && typeof window.crypto.getRandomValues === "function") {
      const buf = new Uint32Array(1);
      window.crypto.getRandomValues(buf);
      randFloat = buf[0] / 4294967296;
    } else {
      randFloat = Math.random();
    }
    const j = Math.floor(randFloat * (i + 1));
    [copy[i], copy[j]] = [copy[j], copy[i]];
  }
  return copy.slice(0, limit);
}

function buildRailCard(item, slotMeta) {
  const name = itemName(item);
  const photoUrl = item.frontImageUrl || "";
  const img = h("img", {
    src: API_BASE + photoUrl,
    alt: `${name} front photo`,
  });
  img.addEventListener("error", () => {
    console.error("Failed loading Rotating Archive photo:", img.src);
    img.replaceWith(
      h("div", { class: "rail-photo-unavailable" }, h("span", {}, "Photo failed to load"))
    );
  });
  const mediaEl = h("div", { class: "rail-photo-frame" }, img);

  const swayClass = slotMeta.altSway ? "hanger-sway-alt" : "hanger-sway";
  const cardBtn = h(
    "button",
    {
      type: "button",
      class: `${swayClass} rail-card`,
      "aria-label": `Open Wardrobe to inspect ${name}`,
      title: `${name}${item.material ? ` (${item.material})` : ""}${item.favorite ? " · Favorited piece" : ""}`,
      onclick: () => show("wardrobe"),
    },
    mediaEl,
    h("p", { class: "rail-caption" }, name)
  );

  return h(
    "div",
    {
      class: [
        "rail-slot",
        `${slotMeta.side}-${slotMeta.index}`,
        slotMeta.focal ? "is-focal" : "",
        slotMeta.topArc ? "is-top-arc" : "",
      ].filter(Boolean).join(" "),
    },
    h(
      "div",
      { class: "garment-upright" },
      h("div", { class: "hanger-stem", "aria-hidden": "true" }),
      cardBtn
    )
  );
}

function renderRotatingArchive() {
  const leftContainer = $("#rod-left-items");
  const rightContainer = $("#rod-right-items");
  const railMeta = $("#archive-rail-meta");
  const stageCopy = $("#archive-stage-copy");
  const emptyCta = $("#archive-empty-cta");
  const footerMeta = $("#archive-footer-meta");
  if (!leftContainer || !rightContainer) return;

  leftContainer.replaceChildren();
  rightContainer.replaceChildren();

  const eligible = items.filter((i) => Boolean(i.frontImageUrl && i.frontImageUrl.trim()));
  const total = eligible.length;
  const pieceWord = total === 1 ? "Piece" : "Pieces";

  if (!archiveDataLoaded) {
    if (railMeta) railMeta.textContent = archiveLoadFailed ? "Archive offline" : "Connecting archive...";
    if (footerMeta) footerMeta.textContent = archiveLoadFailed ? "Offline · 4 Spaces" : "Loading archive...";
    if (stageCopy && archiveLoadFailed) {
      stageCopy.textContent = "Cannot reach the Smart Wardrobe backend. Start the C++ server to load your archive.";
    }
    if (emptyCta) emptyCta.hidden = true;
    return;
  }

  if (railMeta) railMeta.textContent = `Twin Circular Rails · ${total} ${pieceWord}`;
  if (footerMeta) footerMeta.textContent = `${total} ${pieceWord} · 4 Spaces`;

  if (total === 0) {
    archiveRailSelectionIds = null;
    if (emptyCta) emptyCta.hidden = false;
    if (stageCopy) {
      stageCopy.textContent = "No wardrobe items with usable front photos yet. Add a clothing piece with a front photo to populate the rotating archive rails.";
    }
    updateArchiveStageScroll();
    return;
  }

  if (emptyCta) emptyCta.hidden = true;

  // Distribute up to 8 unique image-bearing pieces per page load, prioritizing favorite wardrobe items.
  const slotOrder = [
    { side: "left", index: 1, focal: true, altSway: true, topArc: false },
    { side: "right", index: 1, focal: true, altSway: false, topArc: false },
    { side: "left", index: 0, focal: false, altSway: false, topArc: false },
    { side: "right", index: 0, focal: false, altSway: true, topArc: false },
    { side: "left", index: 2, focal: false, altSway: false, topArc: false },
    { side: "right", index: 2, focal: false, altSway: true, topArc: false },
    { side: "left", index: 3, focal: false, altSway: true, topArc: true },
    { side: "right", index: 3, focal: false, altSway: false, topArc: true },
  ];

  const eligibleById = new Map(eligible.map((item) => [item.id, item]));
  let visibleItems = Array.isArray(archiveRailSelectionIds)
    ? archiveRailSelectionIds.map((id) => eligibleById.get(id)).filter(Boolean)
    : [];

  if (!visibleItems.length) {
    const favPool = eligible.filter((i) => Boolean(i.favorite));
    const pool = favPool.length ? favPool : eligible;
    visibleItems = sampleRandomItems(pool, slotOrder.length);
    archiveRailSelectionIds = visibleItems.map((i) => i.id);
  }

  if (stageCopy) {
    const favCount = eligible.filter((i) => i.favorite).length;
    stageCopy.textContent = favCount
      ? "Highlighting favorite wardrobe pieces on both rails. Scroll to advance forward and choose where to step next."
      : "Scroll to advance both hanging rods forward. Once the rails settle, choose where to step next.";
  }

  visibleItems.forEach((item, idx) => {
    const slot = slotOrder[idx];
    const el = buildRailCard(item, slot);
    if (slot.side === "left") leftContainer.appendChild(el);
    else rightContainer.appendChild(el);
  });

  updateArchiveStageScroll();
}

function renderArchiveDestinationDetails() {
  const count = (t) => items.filter((i) => i.type === t).length;
  const total = items.length;
  const pieceWord = total === 1 ? "garment" : "garments";

  const wDesc = $("#dest-desc-wardrobe");
  const wSum = $("#panel-wardrobe-summary");
  if (!archiveDataLoaded && archiveLoadFailed) {
    if (wDesc) wDesc.textContent = "Backend offline — start the server to browse and filter your wardrobe.";
    if (wSum) wSum.textContent = "Backend offline — live wardrobe counts unavailable.";
    if (oDesc) oDesc.textContent = "Backend offline — start the server to generate outfits or review saved looks.";
    if (oSum) oSum.textContent = "Backend offline — saved outfit and engine status unavailable.";
    if (bDesc) bDesc.textContent = "Backend offline — start the server to check Pinterest OAuth and boards.";
    if (bSum) bSum.textContent = "Backend offline — Pinterest status unavailable.";
    return;
  }

  if (archiveDataLoaded) {
    if (wDesc) wDesc.textContent = `Browse, filter, and inspect all ${total} archived ${pieceWord} by season and occasion.`;
    if (wSum) {
      wSum.textContent = total
        ? `${total} ${total === 1 ? "piece" : "pieces"} ready across ${count("Top")} Tops, ${count("Bottom")} Bottoms, and ${count("Shoes")} Shoes.`
        : "Your wardrobe is currently empty. Add clothing items to unlock outfit generation.";
    }
  }

  const oDesc = $("#dest-desc-outfits");
  const oSum = $("#panel-outfits-summary");
  if (!archiveDataLoaded && archiveLoadFailed) {
    if (wDesc) wDesc.textContent = "Backend offline — start the server to browse and filter your wardrobe.";
    if (wSum) wSum.textContent = "Backend offline — live wardrobe counts unavailable.";
    if (oDesc) oDesc.textContent = "Backend offline — start the server to generate outfits or review saved looks.";
    if (oSum) oSum.textContent = "Backend offline — saved outfit and engine status unavailable.";
    if (bDesc) bDesc.textContent = "Backend offline — start the server to check Pinterest OAuth and boards.";
    if (bSum) bSum.textContent = "Backend offline — Pinterest status unavailable.";
    return;
  }

  if (archiveDataLoaded) {
    const savedCount = savedOutfits.length;
    const aiText = aiConfigured ? "Gemini + rule-based engines ready" : "Rule-based engine ready (Gemini key unset)";
    if (oDesc) oDesc.textContent = `Generate pairings, inspect compatibility scores, rate outfits, and review ${savedCount} saved looks.`;
    if (oSum) oSum.textContent = `${savedCount} saved ${savedCount === 1 ? "outfit" : "outfits"} · ${aiText}.`;
  }

  const bDesc = $("#dest-desc-board");
  const bSum = $("#panel-board-summary");
  const bOpenBtn = document.querySelector('[data-dest-action="board"]');
  if (pinterestStatusLoaded || archiveDataLoaded) {
    let pinText = "Pinterest status unavailable";
    if (pinterestStatusLoaded) {
      if (!pinterestStatus.configured) pinText = "Pinterest OAuth not configured";
      else if (!pinterestStatus.connected) pinText = pinterestStatus.sandbox ? "Pinterest sandbox ready (not connected)" : "Pinterest not connected";
      else pinText = pinterestStatus.sandbox ? "Pinterest connected (Sandbox)" : "Pinterest connected";
    }
    const localBoardsText = `${boards.length} local ${boards.length === 1 ? "board" : "boards"}`;
    if (bDesc) bDesc.textContent = `${pinText}. Reuse OAuth board selection for outfits or manage ${localBoardsText}.`;
    if (bSum) bSum.textContent = `${pinText} · ${localBoardsText}.`;
    if (bOpenBtn) {
      bOpenBtn.textContent = pinterestStatus.connected ? "Select Pinterest Board" : "Open Pinterest Board";
    }
  }
}

function renderFavorites() {
  const favBox = $("#favs");
  if (!favBox) return;
  const favs = getFavs();
  favBox.replaceChildren(
    ...(favs.length ? favs.map((o) => outfitCard(o)) : [h("p", { class: "empty" }, "Favorite an outfit on the Generate tab to keep it here.")])
  );
}

function renderDashboard() {
  renderRotatingArchive();
  renderArchiveDestinationDetails();
  renderFavorites();
}

function initArchiveStageScroll() {
  const stage = $("#stage");
  const rodLeft = $("#rod-left");
  const rodRight = $("#rod-right");
  const stageProgress = $("#stage-progress");
  const rodStatus = $("#rod-status");
  const scrollCueLabel = $("#scroll-cue-label");
  const destEyebrow = $("#dest-eyebrow");
  const motionQuery = window.matchMedia ? window.matchMedia("(prefers-reduced-motion: reduce)") : null;
  let ticking = false;

  const applyMotion = () => {
    ticking = false;
    const reducedMotion = Boolean(motionQuery && motionQuery.matches);

    if (currentView !== "dashboard") {
      if (stageProgress) {
        if (reducedMotion) {
          stageProgress.style.transform = "scaleX(0)";
        } else {
          const scrollY = window.scrollY || window.pageYOffset || 0;
          const docH = Math.max(1, document.documentElement.scrollHeight - window.innerHeight);
          const p = document.documentElement.scrollHeight > window.innerHeight ? Math.max(0, Math.min(1, scrollY / docH)) : 0;
          stageProgress.style.transform = `scaleX(${p})`;
        }
      }
      return;
    }

    if (!stage || !rodLeft || !rodRight) return;

    if (reducedMotion) {
      if (stageProgress) stageProgress.style.transform = "scaleX(0)";
      rodLeft.style.transform = "rotate(0deg)";
      rodRight.style.transform = "rotate(0deg)";
      rodLeft.querySelectorAll(".garment-upright").forEach((el) => { el.style.transform = "rotate(0deg)"; });
      rodRight.querySelectorAll(".garment-upright").forEach((el) => { el.style.transform = "rotate(0deg)"; });
      if (rodStatus) rodStatus.textContent = "Archive Ready · Reduced Motion";
      if (scrollCueLabel) scrollCueLabel.textContent = "Choose a destination below";
      return;
    }

    const scrollY = window.scrollY || window.pageYOffset || 0;
    const stageTop = stage.offsetTop;
    const stageScrollSpan = Math.max(1, stage.offsetHeight - window.innerHeight * 0.7);
    const progress = Math.max(0, Math.min(1, (scrollY - stageTop) / stageScrollSpan));

    if (stageProgress) {
      stageProgress.style.transform = `scaleX(${progress})`;
    }

    const maxAngle = 52;
    const leftAngle = progress * maxAngle;
    const rightAngle = -progress * maxAngle;

    rodLeft.style.transform = `rotate(${leftAngle}deg)`;
    rodRight.style.transform = `rotate(${rightAngle}deg)`;

    rodLeft.querySelectorAll(".garment-upright").forEach((el) => {
      el.style.transform = `rotate(${-leftAngle}deg)`;
    });
    rodRight.querySelectorAll(".garment-upright").forEach((el) => {
      el.style.transform = `rotate(${-rightAngle}deg)`;
    });

    const settled = progress >= 0.96;
    if (rodStatus) {
      rodStatus.textContent = settled ? "Rails Settled · Tabs Ready" : "Rails Active · Scroll to Rotate";
    }
    if (scrollCueLabel) {
      scrollCueLabel.textContent = settled ? "Rails settled — choose a tab below" : "Scroll to rotate rails";
    }
    if (destEyebrow) {
      destEyebrow.textContent = settled ? "Rails Settled · Choose Destination" : "Archive Destinations";
    }
  };

  updateArchiveStageScroll = applyMotion;

  window.addEventListener("scroll", () => {
    if (!ticking) {
      window.requestAnimationFrame(applyMotion);
      ticking = true;
    }
  }, { passive: true });

  if (motionQuery && motionQuery.addEventListener) {
    motionQuery.addEventListener("change", applyMotion);
  }

  // Destination tab cards & preview strip wiring
  const tabBtns = [...document.querySelectorAll(".dest-tab-btn")];
  const panels = [...document.querySelectorAll(".dest-panel")];

  const activateDestTab = (btn) => {
    const targetId = btn.getAttribute("data-tab-target");
    tabBtns.forEach((b) => {
      const active = b === btn;
      b.classList.toggle("is-active", active);
      b.setAttribute("aria-selected", active ? "true" : "false");
    });
    panels.forEach((p) => {
      p.hidden = p.id !== targetId;
    });
  };

  tabBtns.forEach((btn, idx) => {
    btn.addEventListener("click", () => activateDestTab(btn));
    btn.addEventListener("keydown", (e) => {
      let nextIdx = null;
      if (e.key === "ArrowRight") nextIdx = (idx + 1) % tabBtns.length;
      else if (e.key === "ArrowLeft") nextIdx = (idx - 1 + tabBtns.length) % tabBtns.length;
      else if (e.key === "Home") nextIdx = 0;
      else if (e.key === "End") nextIdx = tabBtns.length - 1;
      if (nextIdx !== null) {
        e.preventDefault();
        tabBtns[nextIdx].focus();
        activateDestTab(tabBtns[nextIdx]);
      }
    });
  });

  document.querySelectorAll("[data-dest-action]").forEach((btn) => {
    btn.addEventListener("click", () => {
      const action = btn.getAttribute("data-dest-action");
      if (action === "wardrobe") show("wardrobe");
      else if (action === "outfits") show("recommend");
      else if (action === "add") show("add");
      else if (action === "board") openPinterestBoardExperience();
      else if (action === "local-boards") show("boards");
    });
  });
}

// ---------- wardrobe & similarity ----------
async function toggleItemFavorite(item, btn) {
  const nextFav = !item.favorite;
  if (btn) btn.disabled = true;
  try {
    const updated = await api(`/api/clothes/${item.id}/favorite`, {
      method: "POST",
      body: JSON.stringify({ favorite: nextFav }),
    });
    const norm = normalizeItem(updated);
    items = items.map((x) => (x.id === norm.id ? norm : x));
    renderWardrobe();
    toast(norm.favorite ? `${itemName(norm)} added to favorite pieces` : `${itemName(norm)} removed from favorite pieces`);
  } catch (e) {
    toast(e.message);
  } finally {
    if (btn) btn.disabled = false;
  }
}

function itemCard(i, withActions = false) {
  const metaParts = [i.subtype, i.material].filter(Boolean);
  const favBtn = h(
    "button",
    {
      type: "button",
      class: "piece-fav-btn" + (i.favorite ? " is-active" : ""),
      "aria-pressed": i.favorite ? "true" : "false",
      "aria-label": i.favorite
        ? `Remove ${itemName(i)} from favorite pieces`
        : `Favorite ${itemName(i)} for Rotating Archive`,
      title: i.favorite
        ? "Favorited piece (prioritized in Rotating Archive)"
        : "Favorite piece (prioritize in Rotating Archive)",
      onclick: (e) => toggleItemFavorite(i, e.currentTarget),
    },
    i.favorite ? "\u2665" : "\u2661"
  );
  return h(
    "article",
    { class: "card clothing-card", tabindex: "0" },
    itemMediaElement(i),
    h(
      "div",
      { class: "body" },
      h(
        "div",
        { class: "card-head-row" },
        h("div", { class: "name" }, itemName(i)),
        h("div", { class: "card-head-meta" }, h("span", { class: "mono-eyebrow" }, i.type), favBtn)
      ),
      h("div", { class: "muted" }, metaParts.join(" \u2022 ")),
      h("div", { class: "muted" }, `${i.occasions.join(", ")} \u2022 ${i.seasons.join(", ")}`),
      withActions &&
        h(
          "div",
          { class: "card-actions-divider" },
          h("button", { type: "button", class: "small", onclick: () => startEdit(i) }, "Edit"),
          h("button", { type: "button", class: "small", onclick: () => findSimilarForItem(i) }, "Find similar"),
          h("button", { type: "button", class: "small danger", onclick: () => removeItem(i) }, "Delete")
        )
    )
  );
}

function renderWardrobeTypePills() {
  const box = $("#wardrobe-type-pills");
  const typeSelect = $("#f-type");
  if (!box || !typeSelect) return;
  const activeType = typeSelect.value;
  const count = (t) => items.filter((i) => i.type === t).length;
  const pills = [
    { value: "", label: `All Types (${items.length})` },
    { value: "Top", label: `Tops (${count("Top")})` },
    { value: "Bottom", label: `Bottoms (${count("Bottom")})` },
    { value: "Shoes", label: `Shoes (${count("Shoes")})` },
  ];
  box.replaceChildren(
    ...pills.map((p) =>
      h(
        "button",
        {
          type: "button",
          class: "type-pill",
          "aria-pressed": activeType === p.value ? "true" : "false",
          onclick: () => {
            typeSelect.value = p.value;
            fill($("#f-subtype"), SUBTYPES[p.value] || ALL_SUBTYPES, "All subtypes");
            renderWardrobe();
          },
        },
        p.label
      )
    )
  );
}

function renderWardrobe() {
  renderWardrobeTypePills();
  const q = $("#f-search").value.trim().toLowerCase();
  const f = { type: $("#f-type").value, subtype: $("#f-subtype").value, color: $("#f-color").value };
  const occ = $("#f-occasion").value;
  const sea = $("#f-season").value;
  const list = items.filter(
    (i) =>
      (!f.type || i.type === f.type) &&
      (!f.subtype || i.subtype === f.subtype) &&
      (!f.color || i.color === f.color) &&
      (!occ || i.occasions.includes(occ)) &&
      (!sea || i.seasons.includes(sea)) &&
      (!q || [i.type, i.subtype, i.color, i.material, ...i.occasions, ...i.seasons].join(" ").toLowerCase().includes(q))
  );
  $("#count").textContent = `Showing ${list.length} of ${items.length} ${items.length === 1 ? "piece" : "pieces"}`;
  $("#wardrobe").replaceChildren(
    ...(list.length
      ? list.map((i) => itemCard(i, true))
      : [h("p", { class: "empty" }, items.length ? "No items match these filters." : "Your wardrobe is empty. Add clothing to get started.")])
  );
  updateWorkspaceFooterMeta(currentView);
}

async function findSimilarForItem(sourceItem) {
  const panel = $("#similar-panel");
  panel.hidden = false;
  panel.replaceChildren(h("p", { class: "muted" }, `Finding items similar to ${itemName(sourceItem)}...`));
  try {
    const d = await api(`/api/clothes/${sourceItem.id}/similar`);
    const matches = d.matches || [];
    panel.replaceChildren(
      h(
        "div",
        { class: "split-head", style: "margin-bottom:0" },
        h("h3", {}, `Similar to ${itemName(sourceItem)}`),
        h("button", { class: "small", onclick: () => { panel.hidden = true; } }, "Close")
      ),
      matches.length
        ? h(
            "div",
            { class: "grid" },
            matches.map((m) => {
              const item = normalizeItem(m.item);
              return h(
                "article",
                { class: "card" },
                itemMediaElement(item),
                h(
                  "div",
                  { class: "body" },
                  h("div", { class: "name" }, `${itemName(item)} (${m.score}% match)`),
                  h("div", { class: "muted" }, (m.reasons || []).join(" \u2022 "))
                )
              );
            })
          )
        : h("p", { class: "muted" }, "No similar items found in your wardrobe yet.")
    );
  } catch (e) {
    panel.replaceChildren(h("div", { class: "error" }, e.message));
  }
}

async function removeItem(i) {
  if (!confirm(`Delete ${itemName(i)}? This will also update any saved outfits, ratings, or boards referencing it.`)) return;
  try {
    await api(`/api/clothes/${i.id}`, { method: "DELETE" });
    await Promise.all([loadItems(), loadSavedOutfits(), loadBoards(), loadRatings()]);
    renderWardrobe();
    toast("Item deleted");
  } catch (e) {
    toast(e.message);
  }
}

// ---------- add / edit form + front/back photos + material + AI attribute extraction ----------
function chips(box, name, opts) {
  box.replaceChildren(...opts.map((o) => h("label", {}, h("input", { type: "checkbox", name, value: o }), h("span", {}, o))));
}
const checked = (name) => [...document.querySelectorAll(`input[name=${name}]:checked`)].map((c) => c.value);
const setChecked = (name, vals) => {
  const lowerSet = new Set(vals.map((v) => String(v).toLowerCase()));
  document.querySelectorAll(`input[name=${name}]`).forEach((c) => (c.checked = lowerSet.has(c.value.toLowerCase())));
};

function clearPreviewUrl(side) {
  if (side === "front" && currentFrontPreviewUrl) {
    URL.revokeObjectURL(currentFrontPreviewUrl);
    currentFrontPreviewUrl = null;
  }
  if (side === "back" && currentBackPreviewUrl) {
    URL.revokeObjectURL(currentBackPreviewUrl);
    currentBackPreviewUrl = null;
  }
}

function setFormImagePreview(side, url) {
  const box = $(side === "back" ? "#i-back-preview" : "#i-front-preview");
  const img = $(side === "back" ? "#i-back-thumb" : "#i-front-thumb");
  if (!box || !img) return;
  if (url) {
    img.src = url;
    box.hidden = false;
  } else {
    img.removeAttribute("src");
    box.hidden = true;
  }
}

function resetForm() {
  editingId = null;
  pendingFrontFile = null;
  pendingBackFile = null;
  clearExistingFront = false;
  clearExistingBack = false;
  clearPreviewUrl("front");
  clearPreviewUrl("back");
  if ($("#i-front-image")) $("#i-front-image").value = "";
  if ($("#i-back-image")) $("#i-back-image").value = "";
  setFormImagePreview("front", "");
  setFormImagePreview("back", "");
  if ($("#ai-hint")) $("#ai-hint").value = "";
  if ($("#ai-extract-msg")) $("#ai-extract-msg").textContent = "";
  if ($("#i-material")) $("#i-material").value = "";
  if ($("#add-eyebrow")) $("#add-eyebrow").textContent = "03 · New Garment Entry";
  $("#form-title").textContent = "Add clothing";
  $("#save-btn").textContent = "Add to wardrobe";
  $("#cancel-btn").hidden = true;
  showError("#form-error", "");
  $("#i-type").value = "Top";
  fill($("#i-subtype"), SUBTYPES.Top);
  $("#i-color").selectedIndex = 0;
  setChecked("occ", []);
  setChecked("sea", []);
}

function startEdit(i) {
  show("add");
  editingId = i.id;
  pendingFrontFile = null;
  pendingBackFile = null;
  clearExistingFront = false;
  clearExistingBack = false;
  clearPreviewUrl("front");
  clearPreviewUrl("back");
  $("#i-front-image").value = "";
  $("#i-back-image").value = "";
  setFormImagePreview("front", i.frontImageUrl ? API_BASE + i.frontImageUrl : "");
  setFormImagePreview("back", i.backImageUrl ? API_BASE + i.backImageUrl : "");
  if ($("#add-eyebrow")) $("#add-eyebrow").textContent = "03 · Edit Archived Garment";
  $("#form-title").textContent = "Edit clothing";
  $("#save-btn").textContent = "Save changes";
  $("#cancel-btn").hidden = false;
  $("#i-type").value = i.type;
  fill($("#i-subtype"), SUBTYPES[i.type] || []);
  $("#i-subtype").value = i.subtype;
  $("#i-color").value = i.color;
  $("#i-material").value = i.material || "";
  setChecked("occ", i.occasions);
  setChecked("sea", i.seasons);
}

async function extractAttributesWithAi() {
  showError("#form-error", "");
  const msgEl = $("#ai-extract-msg");
  const btn = $("#ai-extract-btn");
  const hint = $("#ai-hint").value.trim();

  if (!pendingFrontFile && !pendingBackFile && !hint && !editingId) {
    showError("#form-error", "Select a photo or enter a description first to use AI attribute extraction.");
    return;
  }

  btn.disabled = true;
  btn.textContent = "Analyzing...";
  msgEl.textContent = "Requesting attribute analysis from Gemini...";

  try {
    let data;
    if (pendingFrontFile || pendingBackFile) {
      const fd = new FormData();
      if (pendingFrontFile) fd.append("frontImage", pendingFrontFile);
      if (pendingBackFile) fd.append("backImage", pendingBackFile);
      if (hint) fd.append("description", hint);
      data = await api("/api/ai/extract-attributes", { method: "POST", body: fd });
    } else {
      const payload = editingId ? { clothingId: editingId, description: hint } : { description: hint };
      data = await api("/api/ai/extract-attributes", { method: "POST", body: JSON.stringify(payload) });
    }

    const a = data.attributes;
    if (a && a.type && SUBTYPES[a.type]) {
      $("#i-type").value = a.type;
      fill($("#i-subtype"), SUBTYPES[a.type]);
      if (a.subtype) $("#i-subtype").value = a.subtype;
    }
    if (a && a.color && Object.keys(COLORS).includes(a.color)) {
      $("#i-color").value = a.color;
    }
    if (a && typeof a.material === "string" && a.material.trim()) {
      $("#i-material").value = a.material.trim();
    }
    if (a && Array.isArray(a.occasions)) {
      setChecked("occ", a.occasions);
    }
    if (a && Array.isArray(a.seasons)) {
      setChecked("sea", a.seasons);
    }
    msgEl.textContent = `Extracted: ${a.color} ${a.subtype}${a.material ? ` (${a.material})` : ""} — ${(a.occasions || []).join(", ")}. Review and save.`;
  } catch (e) {
    msgEl.textContent = "";
    showError("#form-error", e.message);
  }
  btn.disabled = false;
  btn.textContent = "Extract attributes from photo/text";
}

async function saveItem() {
  showError("#form-error", "");
  if (!editingId && !pendingFrontFile) {
    return showError("#form-error", "Please select a front photo when adding a new clothing item.");
  }
  if (pendingFrontFile) {
    const fileErr = validateImageFile(pendingFrontFile);
    if (fileErr) return showError("#form-error", fileErr);
  }
  if (pendingBackFile) {
    const fileErr = validateImageFile(pendingBackFile);
    if (fileErr) return showError("#form-error", fileErr);
  }

  const body = {
    type: $("#i-type").value,
    subtype: $("#i-subtype").value,
    color: $("#i-color").value,
    material: $("#i-material").value.trim(),
    occasions: checked("occ"),
    seasons: checked("sea"),
  };
  if (editingId && clearExistingFront && !pendingFrontFile) {
    body.frontImagePath = "";
    body.imagePath = "";
  }
  if (editingId && clearExistingBack && !pendingBackFile) {
    body.backImagePath = "";
  }
  if (!body.occasions.length || !body.seasons.length) {
    return showError("#form-error", "Select at least one occasion and one season.");
  }

  try {
    const endpoint = editingId ? `/api/clothes/${editingId}` : "/api/clothes";
    const method = editingId ? "PUT" : "POST";

    if (pendingFrontFile || pendingBackFile) {
      const fd = new FormData();
      fd.append("item", JSON.stringify(body));
      if (pendingFrontFile) fd.append("frontImage", pendingFrontFile);
      if (pendingBackFile) fd.append("backImage", pendingBackFile);
      await api(endpoint, { method, body: fd });
    } else {
      await api(endpoint, { method, body: JSON.stringify(body) });
    }

    toast(editingId ? "Changes saved" : "Added to wardrobe");
    await Promise.all([loadItems(), loadSavedOutfits(), loadBoards()]);
    show("wardrobe");
  } catch (e) {
    showError("#form-error", e.message);
  }
}

// ---------- recommendations & starred favs ----------
const favKey = (o) => [o.top, o.bottom, o.shoes].join("|");
function getFavs() {
  try { return JSON.parse(localStorage.getItem("sw-favs")) || []; } catch { return []; }
}
function toggleFav(o) {
  const favs = getFavs(), k = favKey(o), has = favs.some((f) => favKey(f) === k);
  try { localStorage.setItem("sw-favs", JSON.stringify(has ? favs.filter((f) => favKey(f) !== k) : [...favs, o])); } catch { /* ignore */ }
  return !has;
}

function buildOutfitExplanationNote(o, meta = null) {
  const parts = [];
  if (Array.isArray(o.reason)) {
    o.reason.forEach((r) => {
      const t = String(r || "").trim();
      if (t) parts.push(t);
    });
  } else if (o.reason) {
    const t = String(o.reason).trim();
    if (t) parts.push(t);
  }
  const sourceLabel = o.sourceLabel || (meta && meta.sourceLabel) || "";
  const boardName = o.boardName || (meta && meta.boardName) || "";
  if (sourceLabel) parts.push(`Source: ${sourceLabel}`);
  if (boardName) parts.push(`Pinterest board: ${boardName}`);
  if (Array.isArray(o.pinRefs) && o.pinRefs.length) {
    parts.push(`Pins: ${o.pinRefs.map((ref) => ref.title || ref.pinId).filter(Boolean).join(", ")}`);
  }
  return parts.join(" | ");
}

async function quickSaveRecommendedOutfit(o, meta = null) {
  const ids = [o.topId, o.bottomId, o.shoesId].filter((id) => Number.isInteger(id) && id > 0);
  if (!ids.length) {
    return toast("Missing item IDs for this outfit.");
  }
  const defaultName = o.title || `${o.top} + ${o.bottom}`;
  const name = prompt("Name this custom outfit:", defaultName);
  if (!name || !name.trim()) return;
  const selectedOcc = (meta && meta.occasion) || $("#r-occasion").value || "";
  const explanationNotes = buildOutfitExplanationNote(o, meta);
  try {
    await api("/api/outfits", {
      method: "POST",
      body: JSON.stringify({
        name: name.trim(),
        itemIds: ids,
        occasions: selectedOcc ? [selectedOcc] : [],
        notes: explanationNotes,
      }),
    });
    await loadSavedOutfits();
    updateWorkspaceFooterMeta(currentView);
    toast("Outfit saved to Saved outfits");
  } catch (e) {
    toast(e.message);
  }
}

function isSafeHttpUrl(u) {
  return typeof u === "string" && (u.startsWith("https://") || u.startsWith("http://"));
}

function buildRatingBar(itemIds, initialRating = 0) {
  const validIds = itemIds.filter((id) => Number.isInteger(id) && id > 0);
  if (!validIds.length) return null;
  const outfitKey = makeOutfitKeyFromIds(validIds);
  let current = ratingsMap[outfitKey] ?? initialRating ?? 0;

  const label = h("span", { class: "rating-label" }, current ? `Rated ${current}/5` : "Not rated");
  const stars = [1, 2, 3, 4, 5].map((n) =>
    h("button", {
      type: "button",
      class: "star-btn" + (n <= current ? " on" : ""),
      "aria-label": `Rate ${n} out of 5 stars`,
      "aria-pressed": n === current ? "true" : "false",
      title: `${n} star${n > 1 ? "s" : ""}`,
    }, n <= current ? "\u2605" : "\u2606")
  );
  const clearBtn = h("button", {
    type: "button",
    class: "small",
    "aria-label": "Clear outfit rating",
    hidden: !current,
  }, "Clear");

  function syncUi(val) {
    current = val;
    stars.forEach((btn, idx) => {
      const num = idx + 1;
      btn.classList.toggle("on", num <= val);
      btn.textContent = num <= val ? "\u2605" : "\u2606";
      btn.setAttribute("aria-pressed", num === val ? "true" : "false");
    });
    label.textContent = val ? `Rated ${val}/5` : "Not rated";
    clearBtn.hidden = !val;
  }

  stars.forEach((btn, idx) => {
    const ratingVal = idx + 1;
    btn.addEventListener("click", async (e) => {
      e.stopPropagation();
      try {
        const res = await api("/api/outfits/ratings", {
          method: "POST",
          body: JSON.stringify({ itemIds: validIds, rating: ratingVal }),
        });
        ratingsMap[res.outfitKey || outfitKey] = ratingVal;
        syncUi(ratingVal);
        toast(`Saved ${ratingVal}/5 rating (future recommendations updated)`);
      } catch (err) {
        toast(err.message);
      }
    });
  });

  clearBtn.addEventListener("click", async (e) => {
    e.stopPropagation();
    try {
      await api(`/api/outfits/ratings?key=${encodeURIComponent(outfitKey)}`, { method: "DELETE" });
      delete ratingsMap[outfitKey];
      syncUi(0);
      toast("Outfit rating cleared");
    } catch (err) {
      toast(err.message);
    }
  });

  const bar = h("div", { class: "rating-bar", role: "group", "aria-label": "Rate this outfit 1 to 5 stars" }, ...stars, label, clearBtn);
  bar.addEventListener("click", (e) => e.stopPropagation());
  return bar;
}

function buildOutfitSlotMedia(itemObj, fallbackLabel, roleLabel) {
  const frontUrl = itemObj && (itemObj.frontImageUrl || itemObj.imageUrl || "");
  let inner;
  if (frontUrl) {
    const img = h("img", {
      src: API_BASE + frontUrl,
      alt: `${itemObj ? itemName(itemObj) : fallbackLabel} (${roleLabel})`,
    });
    img.addEventListener("error", () => {
      console.error("Failed loading outfit garment photo:", img.src);
      img.replaceWith(
        h("div", { class: "rail-photo-unavailable" }, h("span", {}, "Photo failed"))
      );
    });
    inner = img;
  } else {
    inner = h(
      "div",
      { class: "rail-photo-unavailable" },
      h("span", {}, "No photo")
    );
  }
  return h(
    "div",
    { class: "outfit-triptych-slot" },
    inner,
    h("span", { class: "outfit-triptych-role" }, roleLabel)
  );
}

function outfitCard(o, genMeta = null) {
  const effectiveMeta = genMeta || {
    sourceLabel: o.sourceLabel || "",
    occasion: o.occasion || "",
    season: o.season || "",
    boardName: o.boardName || "",
  };
  const why = Array.isArray(o.reason) ? o.reason : o.reason ? [o.reason] : [];
  const pinRefs = Array.isArray(o.pinRefs) ? o.pinRefs : [];
  const itemIds = [o.topId, o.bottomId, o.shoesId].filter((id) => Number.isInteger(id) && id > 0);
  const itemsById = new Map(items.map((x) => [x.id, x]));
  const topItem = itemsById.get(o.topId) || null;
  const bottomItem = itemsById.get(o.bottomId) || null;
  const shoesItem = itemsById.get(o.shoesId) || null;

  const isFav = getFavs().some((f) => favKey(f) === favKey(o));
  const favSnapshot = { ...o, sourceLabel: effectiveMeta.sourceLabel, occasion: effectiveMeta.occasion, season: effectiveMeta.season, boardName: effectiveMeta.boardName };
  const favBtn = h("button", {
    type: "button",
    class: "fav" + (isFav ? " on" : ""),
    "aria-label": isFav ? "Remove from Favorite recommendations" : "Save to Favorite recommendations",
    "aria-pressed": isFav ? "true" : "false",
    title: "Save to Favorite recommendations (saved in this browser)",
  }, isFav ? "\u2665 Favorited" : "\u2661 Favorite");
  favBtn.addEventListener("click", (e) => {
    e.stopPropagation();
    const nowFav = toggleFav(favSnapshot);
    favBtn.classList.toggle("on", nowFav);
    favBtn.textContent = nowFav ? "\u2665 Favorited" : "\u2661 Favorite";
    favBtn.setAttribute("aria-pressed", nowFav ? "true" : "false");
    favBtn.setAttribute("aria-label", nowFav ? "Remove from Favorite recommendations" : "Save to Favorite recommendations");
  });

  const panelId = `outfit-why-${++outfitWhyCounter}`;
  const contextParts = [
    effectiveMeta.occasion,
    effectiveMeta.season,
    effectiveMeta.sourceLabel,
    effectiveMeta.boardName ? `Board: ${effectiveMeta.boardName}` : "",
  ].filter(Boolean);

  const metaBits = [`${o.score}% MATCH`, effectiveMeta.occasion || "", effectiveMeta.sourceLabel || ""].filter(Boolean);

  const whyPanel = h(
    "div",
    { id: panelId, class: "outfit-why-panel", hidden: true },
    h("span", { class: "mono-eyebrow sage" }, "Why this outfit?"),
    contextParts.length > 0 && h("div", { class: "muted" }, contextParts.join(" \u2022 ")),
    why.length
      ? h("ul", { class: "why" }, why.map((w) => h("li", {}, w)))
      : h("p", { class: "muted", style: "margin:0" }, "No rationale was returned by the generator for this outfit."),
    pinRefs.length > 0 &&
      h(
        "div",
        { class: "pin-refs" },
        h("strong", {}, "Inspired by Pinterest Pins:"),
        pinRefs.map((ref) =>
          h(
            "div",
            { class: "pin-ref-item" },
            isSafeHttpUrl(ref.imageUrl) && h("img", { src: ref.imageUrl, alt: ref.title || ref.pinId }),
            h(
              "div",
              {},
              isSafeHttpUrl(ref.link)
                ? h("a", { href: ref.link, target: "_blank", rel: "noopener noreferrer", onclick: (ev) => ev.stopPropagation() }, ref.title || `Pin ${ref.pinId}`)
                : h("span", {}, ref.title || `Pin ${ref.pinId}`),
              ref.note && h("div", { class: "muted" }, ref.note)
            )
          )
        )
      )
  );

  const displayTitle = o.title || `${o.top} + ${o.bottom}`;
  const titleBtn = h("button", {
    type: "button",
    class: "outfit-title-btn",
    "aria-expanded": "false",
    "aria-controls": panelId,
  }, displayTitle);

  const whyToggleBtn = h("button", {
    type: "button",
    class: "small",
    "aria-expanded": "false",
    "aria-controls": panelId,
  }, "Why this outfit?");

  const toggleWhy = () => {
    const nextOpen = whyPanel.hidden;
    whyPanel.hidden = !nextOpen;
    titleBtn.setAttribute("aria-expanded", nextOpen ? "true" : "false");
    whyToggleBtn.setAttribute("aria-expanded", nextOpen ? "true" : "false");
    whyToggleBtn.textContent = nextOpen ? "Hide explanation" : "Why this outfit?";
  };

  titleBtn.addEventListener("click", (e) => {
    e.stopPropagation();
    toggleWhy();
  });
  whyToggleBtn.addEventListener("click", (e) => {
    e.stopPropagation();
    toggleWhy();
  });

  const canSaveCustom = Number.isInteger(o.topId) && o.topId > 0 && Number.isInteger(o.bottomId) && o.bottomId > 0;
  const saveBtn = canSaveCustom
    ? h("button", {
        type: "button",
        class: "small primary",
        onclick: (e) => {
          e.stopPropagation();
          quickSaveRecommendedOutfit(o, effectiveMeta);
        },
      }, "Save outfit")
    : null;

  const card = h(
    "article",
    { class: "outfit-row-card", tabindex: "0" },
    h(
      "div",
      { class: "outfit-triptych" },
      buildOutfitSlotMedia(topItem, o.top, "Top"),
      buildOutfitSlotMedia(bottomItem, o.bottom, "Bottom"),
      buildOutfitSlotMedia(shoesItem, o.shoes, "Shoes")
    ),
    h(
      "div",
      { class: "outfit-detail" },
      h(
        "div",
        { class: "outfit-meta-top" },
        h("span", { class: "mono-eyebrow sage", title: "Outfit compatibility score" }, metaBits.join(" \u2022 ")),
        favBtn
      ),
      titleBtn,
      h(
        "div",
        { class: "outfit-parts-grid" },
        [
          ["Top", o.top, topItem && topItem.material],
          ["Bottom", o.bottom, bottomItem && bottomItem.material],
          ["Shoes", o.shoes, shoesItem && shoesItem.material],
        ].map(([role, text, mat]) =>
          h(
            "div",
            { class: "outfit-part-col" },
            h("span", { class: "mono-eyebrow" }, role),
            h("span", { class: "outfit-part-name" }, text || "Unavailable"),
            mat && h("span", { class: "muted" }, mat)
          )
        )
      ),
      whyPanel,
      h(
        "div",
        { class: "outfit-action-row" },
        h("div", { class: "actions" }, saveBtn, whyToggleBtn),
        buildRatingBar(itemIds, o.rating || 0)
      )
    )
  );

  card.addEventListener("click", (e) => {
    if (e.target.closest("button, a, input, select, .rating-bar, .pin-refs")) return;
    toggleWhy();
  });
  card.addEventListener("keydown", (e) => {
    if (e.target !== card) return;
    if (e.key === "Enter" || e.key === " ") {
      e.preventDefault();
      toggleWhy();
    }
  });

  return card;
}

function setSourceBanner(kind, text) {
  const el = $("#r-source-banner");
  if (!el) return;
  if (!text) {
    el.hidden = true;
    el.textContent = "";
    return;
  }
  el.hidden = false;
  el.className = "source-banner " + kind;
  el.textContent = text;
}

function getSelectedAnchorIds() {
  return [...document.querySelectorAll("input[name=gen-item]:checked")]
    .map((c) => Number(c.value))
    .filter((id) => Number.isInteger(id) && id > 0);
}

function syncAnchorClearButton() {
  const clearBtn = $("#gen-clear-anchors-btn");
  const statusEl = $("#gen-anchor-status");
  const anchorIds = getSelectedAnchorIds();
  if (clearBtn) {
    clearBtn.hidden = anchorIds.length === 0;
  }
  if (!statusEl) return;
  if (!anchorIds.length) {
    statusEl.textContent = "No anchors selected — generating from your whole eligible wardrobe.";
    return;
  }
  const byType = { Top: [], Bottom: [], Shoes: [] };
  anchorIds.forEach((id) => {
    const it = items.find((x) => x.id === id);
    if (it && byType[it.type]) byType[it.type].push(itemName(it));
  });
  const parts = [];
  const missing = [];
  ["Top", "Bottom", "Shoes"].forEach((t) => {
    const chosen = byType[t];
    if (!chosen.length) {
      missing.push(t);
    } else if (chosen.length === 1) {
      parts.push(`${t}: ${chosen[0]}`);
    } else {
      parts.push(`${t}: any of ${chosen.length} (${chosen.join(" / ")})`);
    }
  });
  const fillNote = missing.length
    ? ` Unselected categories (${missing.join(", ")}) filled from compatible items.`
    : "";
  statusEl.textContent = `Anchors (${parts.join(" · ")}).${fillNote}`;
}

function renderGenerateAnchorPicker() {
  const picker = $("#gen-items-picker");
  if (!picker) return;
  const previouslySelected = new Set(getSelectedAnchorIds());
  if (!items.length) {
    picker.replaceChildren(h("p", { class: "muted", style: "margin:0.35rem" }, "Add clothing items first, or leave blank once added to use your whole wardrobe."));
    syncAnchorClearButton();
    return;
  }
  picker.replaceChildren(
    ...items.map((i) => {
      const cb = h("input", {
        type: "checkbox",
        name: "gen-item",
        value: String(i.id),
        checked: previouslySelected.has(i.id),
      });
      cb.addEventListener("change", syncAnchorClearButton);
      return h(
        "label",
        { class: "picker-item" },
        cb,
        i.imageUrl
          ? h("img", { src: API_BASE + i.imageUrl, alt: itemName(i) })
          : h("span", { style: `display:inline-block;width:24px;height:24px;border-radius:4px;background:${COLORS[i.color] || "#2a2a29"};border:1px solid var(--line);` }),
        h("span", {}, `${itemName(i)} (${i.type})`)
      );
    })
  );
  syncAnchorClearButton();
}

async function generate() {
  showError("#r-error", "");
  setSourceBanner("", "");
  const btn = $("#gen-btn");
  btn.disabled = true;
  btn.textContent = "Generating fallback...";
  const occasion = $("#r-occasion").value;
  const season = $("#r-season").value;
  const anchorIds = getSelectedAnchorIds();
  const anchorItems = anchorIds.map((id) => items.find((it) => it.id === id)).filter(Boolean);
  try {
    const payload = { occasion, season, maxResults: 10 };
    if (anchorIds.length) {
      payload.anchorItemIds = anchorIds;
    }
    const d = await api("/api/outfits/generate", {
      method: "POST",
      body: JSON.stringify(payload),
    });
    const list = d.outfits || [];
    const anchorNote = anchorItems.length
      ? ` Built around anchors: ${anchorItems.map((it) => itemName(it)).join(", ")}.`
      : "";
    lastGeneratedOutfitMeta = {
      sourceLabel: "Rule-based fallback",
      occasion,
      season,
      boardName: "",
    };
    setSourceBanner("fallback", `Source: Rule-based fallback (offline deterministic compatibility engine — not AI-generated).${anchorNote} Click an outfit card or title for its explanation.`);
    $("#outfits").replaceChildren(
      ...(list.length
        ? list.map((o) => outfitCard(o, lastGeneratedOutfitMeta))
        : [h("p", { class: "empty" }, anchorItems.length
            ? "No valid outfit combines your selected anchor items for this occasion and season under compatibility rules. Try clearing an anchor or changing filters."
            : "No valid outfits for this occasion and season. Add a top, bottom and shoes that match, or try another selection.")])
    );
  } catch (e) {
    showError("#r-error", e.message);
  }
  btn.disabled = false;
  btn.textContent = "Use rule-based fallback (offline)";
}

async function generateInspired() {
  showError("#r-error", "");
  setSourceBanner("", "");

  if (!pinterestStatus.configured) {
    return showError("#r-error", "Pinterest OAuth is not configured on the server. Set credentials or use the rule-based fallback below.");
  }
  if (!pinterestStatus.connected) {
    return showError("#r-error", "Connect your Pinterest account and select a board first, or use the rule-based fallback below.");
  }
  if (!selectedPinterestBoardId) {
    return showError("#r-error", "Select a Pinterest board for inspiration first.");
  }

  const boardObj = pinterestBoards.find((b) => b.id === selectedPinterestBoardId);
  const occasion = $("#r-occasion").value;
  const season = $("#r-season").value;
  const anchorIds = getSelectedAnchorIds();
  const anchorItems = anchorIds.map((id) => items.find((it) => it.id === id)).filter(Boolean);
  const userPrompt = $("#ai-outfit-prompt").value.trim();

  const btn = $("#ai-inspired-btn");
  btn.disabled = true;
  btn.textContent = "Generating with Gemini...";

  try {
    const payload = {
      boardId: selectedPinterestBoardId,
      boardName: boardObj ? boardObj.name : "",
      occasion,
      season,
      prompt: userPrompt,
      includePinImages: $("#pin-include-images").checked,
      includeGarmentImages: $("#pin-include-garment-images").checked,
      maxResults: 4,
    };
    if (anchorIds.length) {
      payload.anchorItemIds = anchorIds;
    }
    const d = await api("/api/outfits/generate-inspired", {
      method: "POST",
      body: JSON.stringify(payload),
    });
    const list = d.outfits || [];
    const accessMsg = d.inspirationAccess && d.inspirationAccess.note ? ` ${d.inspirationAccess.note}` : "";
    const anchorNote = anchorItems.length
      ? ` Anchors: ${anchorItems.map((it) => itemName(it)).join(", ")}.`
      : "";
    lastGeneratedOutfitMeta = {
      sourceLabel: `Gemini (${d.model || "free-tier"}) + Pinterest`,
      occasion,
      season,
      boardName: d.boardName || (boardObj ? boardObj.name : ""),
    };
    setSourceBanner("ai", `Source: Gemini (${d.model || "free-tier"}) + Pinterest board.${accessMsg}${anchorNote} Click an outfit card or title for its explanation.`);
    $("#outfits").replaceChildren(
      ...(list.length ? list.map((o) => outfitCard(o, lastGeneratedOutfitMeta)) : [h("p", { class: "empty" }, anchorItems.length
        ? "No validated Gemini outfit suggestions matched your selected anchor items, occasion/season, or compatibility rules. Try clearing anchors or running the rule-based fallback."
        : "No validated Gemini outfit suggestions returned.")])
    );
  } catch (e) {
    showError("#r-error", `${e.message} You can run the rule-based fallback generator using "Use rule-based fallback (offline)".`);
  }
  btn.disabled = false;
  btn.textContent = "Generate Pinterest + Gemini outfits";
}

// ---------- custom outfits (Phase 2 & 3) ----------
function renderSavedOutfitPicker(selectedIds = []) {
  const selectedSet = new Set(selectedIds);
  const picker = $("#so-items-picker");
  if (!items.length) {
    picker.replaceChildren(h("p", { class: "muted" }, "Add clothing items first before creating an outfit."));
    return;
  }
  picker.replaceChildren(
    ...items.map((i) =>
      h(
        "label",
        { class: "picker-item" },
        h("input", { type: "checkbox", name: "so-item", value: String(i.id), checked: selectedSet.has(i.id) }),
        i.imageUrl
          ? h("img", { src: API_BASE + i.imageUrl, alt: itemName(i) })
          : h("span", { style: `display:inline-block;width:24px;height:24px;border-radius:4px;background:${COLORS[i.color] || "#ccd2da"};border:1px solid #d9dee5;` }),
        h("span", {}, `${itemName(i)} (${i.type})`)
      )
    )
  );
}

function openSavedOutfitForm(outfit = null) {
  editingOutfitId = outfit ? outfit.id : null;
  $("#so-form-title").textContent = outfit ? `Edit outfit: ${outfit.name}` : "Create custom outfit";
  $("#so-name").value = outfit ? outfit.name : "";
  $("#so-notes").value = outfit ? outfit.notes || "" : "";
  renderSavedOutfitPicker(outfit ? outfit.itemIds || [] : []);
  chips($("#so-occasions"), "so-occ", occasions);
  setChecked("so-occ", outfit ? outfit.occasions || [] : []);
  showError("#so-error", "");
  $("#so-form-wrap").hidden = false;
}

function closeSavedOutfitForm() {
  editingOutfitId = null;
  $("#so-form-wrap").hidden = true;
  showError("#so-error", "");
}

async function saveCustomOutfit() {
  showError("#so-error", "");
  const name = $("#so-name").value.trim();
  const notes = $("#so-notes").value.trim();
  const itemIds = [...document.querySelectorAll("input[name=so-item]:checked")].map((c) => Number(c.value));
  const occTags = checked("so-occ");

  if (!name) return showError("#so-error", "Enter an outfit name.");
  if (!itemIds.length) return showError("#so-error", "Select at least one wardrobe item.");

  try {
    await api(editingOutfitId ? `/api/outfits/${editingOutfitId}` : "/api/outfits", {
      method: editingOutfitId ? "PUT" : "POST",
      body: JSON.stringify({ name, itemIds, occasions: occTags, notes }),
    });
    toast(editingOutfitId ? "Outfit updated" : "Custom outfit created");
    closeSavedOutfitForm();
    await Promise.all([loadSavedOutfits(), loadBoards()]);
    renderSavedOutfits();
  } catch (e) {
    showError("#so-error", e.message);
  }
}

async function deleteCustomOutfit(o) {
  if (!confirm(`Delete saved outfit "${o.name}"?`)) return;
  try {
    await api(`/api/outfits/${o.id}`, { method: "DELETE" });
    await Promise.all([loadSavedOutfits(), loadBoards()]);
    renderSavedOutfits();
    toast("Outfit deleted");
  } catch (e) {
    toast(e.message);
  }
}

function savedOutfitCard(o, withActions = true) {
  const resolved = Array.isArray(o.items) ? o.items.map(normalizeItem) : [];
  const topItem = resolved.find((x) => x.type === "Top") || resolved[0] || null;
  const bottomItem = resolved.find((x) => x.type === "Bottom") || resolved[1] || null;
  const shoesItem = resolved.find((x) => x.type === "Shoes") || resolved[2] || null;

  const noteItems = o.notes
    ? String(o.notes).split(/\s*\|\s*/).map((s) => s.trim()).filter(Boolean)
    : [];
  const panelId = `saved-why-${++outfitWhyCounter}`;
  const whyPanel = h(
    "div",
    { id: panelId, class: "outfit-why-panel", hidden: true },
    h("span", { class: "mono-eyebrow sage" }, "Why this outfit? / Saved notes"),
    noteItems.length
      ? h("ul", { class: "why" }, noteItems.map((n) => h("li", {}, n)))
      : h("p", { class: "muted", style: "margin:0" }, "No saved rationale or styling note for this outfit.")
  );

  const titleBtn = h("button", {
    type: "button",
    class: "outfit-title-btn",
    "aria-expanded": "false",
    "aria-controls": panelId,
  }, o.name);

  const whyBtn = h("button", {
    type: "button",
    class: "small",
    "aria-expanded": "false",
    "aria-controls": panelId,
  }, noteItems.length ? "Why this outfit?" : "Details");

  const toggleNotes = () => {
    const open = whyPanel.hidden;
    whyPanel.hidden = !open;
    titleBtn.setAttribute("aria-expanded", open ? "true" : "false");
    whyBtn.setAttribute("aria-expanded", open ? "true" : "false");
    whyBtn.textContent = open ? "Hide notes" : (noteItems.length ? "Why this outfit?" : "Details");
  };

  titleBtn.addEventListener("click", (e) => { e.stopPropagation(); toggleNotes(); });
  whyBtn.addEventListener("click", (e) => { e.stopPropagation(); toggleNotes(); });

  const card = h(
    "article",
    { class: "outfit-row-card", tabindex: "0" },
    h(
      "div",
      { class: "outfit-triptych" },
      topItem ? buildOutfitSlotMedia(topItem, itemName(topItem), topItem.type || "Item") : h("div", { class: "outfit-triptych-slot" }, h("div", { class: "board-empty-frame" }, "Empty")),
      bottomItem ? buildOutfitSlotMedia(bottomItem, itemName(bottomItem), bottomItem.type || "Item") : h("div", { class: "outfit-triptych-slot" }, h("div", { class: "board-empty-frame" }, "Empty")),
      shoesItem ? buildOutfitSlotMedia(shoesItem, itemName(shoesItem), shoesItem.type || "Item") : h("div", { class: "outfit-triptych-slot" }, h("div", { class: "board-empty-frame" }, "Empty"))
    ),
    h(
      "div",
      { class: "outfit-detail" },
      h(
        "div",
        { class: "outfit-meta-top" },
        o.occasions && o.occasions.length
          ? h("div", { class: "tag-row" }, o.occasions.map((occ) => h("span", { class: "tag-pill" }, occ)))
          : h("span", { class: "mono-eyebrow" }, "Saved outfit")
      ),
      titleBtn,
      resolved.length
        ? h("div", { class: "outfit-parts-grid" }, resolved.map((it) =>
            h("div", { class: "outfit-part-col" },
              h("span", { class: "mono-eyebrow" }, it.type),
              h("span", { class: "outfit-part-name" }, itemName(it)),
              it.material && h("span", { class: "muted" }, it.material)
            )
          ))
        : h("p", { class: "muted" }, "All referenced items were deleted. Edit to pick replacement items."),
      whyPanel,
      h(
        "div",
        { class: "outfit-action-row" },
        h(
          "div",
          { class: "actions" },
          whyBtn,
          withActions && h("button", { type: "button", class: "small", onclick: (e) => { e.stopPropagation(); openSavedOutfitForm(o); } }, "Edit"),
          withActions && h("button", { type: "button", class: "small danger", onclick: (e) => { e.stopPropagation(); deleteCustomOutfit(o); } }, "Delete")
        ),
        buildRatingBar(o.itemIds || [], o.rating || 0)
      )
    )
  );

  card.addEventListener("click", (e) => {
    if (e.target.closest("button, a, input, select, .rating-bar")) return;
    toggleNotes();
  });
  card.addEventListener("keydown", (e) => {
    if (e.target !== card) return;
    if (e.key === "Enter" || e.key === " ") {
      e.preventDefault();
      toggleNotes();
    }
  });

  return card;
}

function renderSavedOutfits() {
  const container = $("#saved-outfits");
  if (!container) return;
  container.replaceChildren(
    ...(savedOutfits.length
      ? savedOutfits.map((o) => savedOutfitCard(o, true))
      : [h("p", { class: "empty" }, "No saved outfits match this selection.")])
  );
}

// ---------- custom occasions (Phase 3) ----------
function renderOccasionsManager() {
  const list = $("#occ-list");
  if (!list) return;
  list.replaceChildren(
    ...occasions.map((name) =>
      h(
        "div",
        { class: "occ-row" },
        h("strong", {}, name),
        h(
          "div",
          { class: "actions" },
          h("button", {
            class: "small",
            onclick: async () => {
              const next = prompt(`Rename occasion "${name}" to:`, name);
              if (!next || !next.trim() || next.trim() === name) return;
              showError("#occ-error", "");
              try {
                await api("/api/occasions", { method: "PUT", body: JSON.stringify({ oldName: name, newName: next.trim() }) });
                await Promise.all([loadOccasions(), loadItems(), loadSavedOutfits()]);
                renderOccasionsManager();
                toast("Occasion renamed");
              } catch (e) {
                showError("#occ-error", e.message);
              }
            },
          }, "Rename"),
          h("button", {
            class: "small danger",
            onclick: async () => {
              if (!confirm(`Delete occasion "${name}"?`)) return;
              showError("#occ-error", "");
              try {
                await api(`/api/occasions/${encodeURIComponent(name)}`, { method: "DELETE" });
                await Promise.all([loadOccasions(), loadItems(), loadSavedOutfits()]);
                renderOccasionsManager();
                toast("Occasion deleted");
              } catch (e) {
                showError("#occ-error", e.message);
              }
            },
          }, "Delete")
        )
      )
    )
  );
}

async function addCustomOccasion() {
  showError("#occ-error", "");
  const input = $("#occ-new-name");
  const name = input.value.trim();
  if (!name) return showError("#occ-error", "Enter an occasion name.");
  try {
    await api("/api/occasions", { method: "POST", body: JSON.stringify({ name }) });
    input.value = "";
    await loadOccasions();
    renderOccasionsManager();
    toast("Occasion added");
  } catch (e) {
    showError("#occ-error", e.message);
  }
}

// ---------- inspiration boards (Phase 4) ----------
async function createBoard() {
  showError("#board-error", "");
  const name = $("#b-new-name").value.trim();
  const description = $("#b-new-desc").value.trim();
  if (!name) return showError("#board-error", "Enter a board name.");
  try {
    const created = await api("/api/boards", { method: "POST", body: JSON.stringify({ name, description }) });
    $("#b-new-name").value = "";
    $("#b-new-desc").value = "";
    await loadBoards();
    activeBoardId = created.id;
    renderBoardsList();
    renderBoardDetail();
    toast("Board created");
  } catch (e) {
    showError("#board-error", e.message);
  }
}

async function deleteBoard(b) {
  if (!confirm(`Delete board "${b.name}" and its uploaded inspiration images?`)) return;
  try {
    await api(`/api/boards/${b.id}`, { method: "DELETE" });
    if (activeBoardId === b.id) activeBoardId = null;
    await loadBoards();
    renderBoardsList();
    renderBoardDetail();
    toast("Board deleted");
  } catch (e) {
    showError("#board-error", e.message);
  }
}

function renderBoardsList() {
  const list = $("#boards-list");
  if (!list) return;
  updateWorkspaceFooterMeta(currentView);
  if (!boards.length) {
    list.replaceChildren(h("p", { class: "empty" }, "No local inspiration boards yet. Create one above to collect images, notes, garments, and saved outfits."));
    return;
  }

  list.replaceChildren(
    ...boards.map((b, idx) => {
      const previewSources = [];
      (b.images || []).forEach((img) => {
        if (previewSources.length < 3 && img && img.imageUrl) {
          previewSources.push({ url: API_BASE + img.imageUrl, alt: img.note || `${b.name} inspiration image` });
        }
      });
      (b.items || []).forEach((raw) => {
        if (previewSources.length >= 3) return;
        const it = normalizeItem(raw);
        if (it.frontImageUrl) {
          previewSources.push({ url: API_BASE + it.frontImageUrl, alt: `${itemName(it)} front photo` });
        } else {
          previewSources.push({ color: COLORS[it.color] || "#2a2a29", label: it.subtype });
        }
      });

      const frames = [0, 1, 2].map((slotIdx) => {
        const src = previewSources[slotIdx];
        if (!src) {
          return h("div", { class: "board-preview-frame" }, h("div", { class: "board-empty-frame" }, slotIdx === 0 ? "No images" : "Empty slot"));
        }
        if (src.url) {
          const imgEl = h("img", { src: src.url, alt: src.alt || b.name });
          imgEl.addEventListener("error", () => {
            imgEl.replaceWith(h("div", { class: "board-empty-frame" }, "Unavailable"));
          });
          return h("div", { class: "board-preview-frame" }, imgEl);
        }
        return h(
          "div",
          { class: "board-preview-frame" },
          h("div", { class: "rail-swatch-fallback", style: `background:${src.color}` },
            h("span", { class: "rail-swatch-label" }, src.label || "Piece"))
        );
      });

      const boardNum = String(idx + 1).padStart(2, "0");
      const metaText = `Board ${boardNum} \u2022 ${(b.images || []).length} Images \u2022 ${(b.items || []).length} Items \u2022 ${(b.outfits || []).length} Outfits \u2022 Local`;

      return h(
        "article",
        { class: "board-row" },
        h("div", { class: "board-preview-triptych" }, ...frames),
        h(
          "div",
          { class: "board-row-meta" },
          h("span", { class: "mono-eyebrow sage" }, metaText),
          h("h3", { class: "board-row-title" }, b.name),
          b.description && h("p", { class: "muted", style: "margin:0" }, b.description),
          h(
            "div",
            { class: "actions" },
            h("button", {
              type: "button",
              class: "primary small",
              onclick: () => {
                activeBoardId = b.id;
                renderBoardDetail();
                const detail = $("#board-detail");
                if (detail) {
                  const reduced = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
                  detail.scrollIntoView({ behavior: reduced ? "auto" : "smooth", block: "start" });
                }
              },
            }, "Open board"),
            h("button", { type: "button", class: "small danger", onclick: () => deleteBoard(b) }, "Delete")
          )
        )
      );
    })
  );
}

async function refreshActiveBoard() {
  await loadBoards();
  renderBoardsList();
  renderBoardDetail();
}

function renderBoardDetail() {
  const box = $("#board-detail");
  if (!box) return;
  const b = boards.find((x) => x.id === activeBoardId);
  if (!b) {
    box.hidden = true;
    box.replaceChildren();
    return;
  }
  box.hidden = false;

  // Controls to upload image, add note, attach item, attach outfit, find similar
  const imgFileInput = h("input", { type: "file", accept: "image/jpeg,image/png,image/webp" });
  const imgNoteInput = h("input", { type: "text", placeholder: "Image note (optional)" });
  const uploadBtn = h("button", {
    class: "primary small",
    onclick: async () => {
      const file = imgFileInput.files && imgFileInput.files[0];
      if (!file) return toast("Select an image file first.");
      const err = validateImageFile(file);
      if (err) return showError("#board-error", err);
      const fd = new FormData();
      fd.append("image", file);
      if (imgNoteInput.value.trim()) fd.append("note", imgNoteInput.value.trim());
      try {
        await api(`/api/boards/${b.id}/images`, { method: "POST", body: fd });
        await refreshActiveBoard();
        toast("Inspiration image added");
      } catch (e) {
        showError("#board-error", e.message);
      }
    },
  }, "Upload image");

  const noteInput = h("input", { type: "text", placeholder: "Add a styling note to this board..." });
  const addNoteBtn = h("button", {
    class: "small",
    onclick: async () => {
      const text = noteInput.value.trim();
      if (!text) return;
      try {
        await api(`/api/boards/${b.id}/notes`, { method: "POST", body: JSON.stringify({ text }) });
        await refreshActiveBoard();
        toast("Note added");
      } catch (e) {
        showError("#board-error", e.message);
      }
    },
  }, "Add note");

  const itemSel = h("select", {});
  const attachableItems = items.filter((i) => !(b.clothingIds || []).includes(i.id));
  fill(itemSel, [], attachableItems.length ? "Select wardrobe item to attach..." : "All wardrobe items attached");
  attachableItems.forEach((i) => itemSel.append(h("option", { value: String(i.id) }, `${itemName(i)} (#${i.id})`)));
  const attachItemBtn = h("button", {
    class: "small",
    onclick: async () => {
      if (!itemSel.value) return;
      try {
        await api(`/api/boards/${b.id}/items`, { method: "POST", body: JSON.stringify({ clothingId: Number(itemSel.value) }) });
        await refreshActiveBoard();
      } catch (e) { showError("#board-error", e.message); }
    },
  }, "Attach item");

  const outfitSel = h("select", {});
  const attachableOutfits = savedOutfits.filter((o) => !(b.outfitIds || []).includes(o.id));
  fill(outfitSel, [], attachableOutfits.length ? "Select saved outfit to attach..." : "No unattached saved outfits");
  attachableOutfits.forEach((o) => outfitSel.append(h("option", { value: String(o.id) }, `${o.name} (#${o.id})`)));
  const attachOutfitBtn = h("button", {
    class: "small",
    onclick: async () => {
      if (!outfitSel.value) return;
      try {
        await api(`/api/boards/${b.id}/outfits`, { method: "POST", body: JSON.stringify({ outfitId: Number(outfitSel.value) }) });
        await refreshActiveBoard();
      } catch (e) { showError("#board-error", e.message); }
    },
  }, "Attach outfit");

  // Find similar in wardrobe inside board
  const simType = h("select", {});
  fill(simType, Object.keys(SUBTYPES), "Any category");
  const simColor = h("select", {});
  fill(simColor, Object.keys(COLORS), "Any color");
  const simOcc = h("select", {});
  fill(simOcc, occasions, "Any occasion");
  const simResults = h("div", { class: "grid" });
  const simBtn = h("button", {
    class: "small primary",
    onclick: async () => {
      try {
        const d = await api("/api/clothes/similar", {
          method: "POST",
          body: JSON.stringify({
            type: simType.value,
            color: simColor.value,
            occasions: simOcc.value ? [simOcc.value] : [],
            maxResults: 6,
          }),
        });
        const matches = d.matches || [];
        simResults.replaceChildren(
          ...(matches.length
            ? matches.map((m) => {
                const it = normalizeItem(m.item);
                return h(
                  "article",
                  { class: "card" },
                  itemMediaElement(it),
                  h(
                    "div",
                    { class: "body" },
                    h("div", { class: "name" }, `${itemName(it)} (${m.score}%)`),
                    h("div", { class: "muted" }, (m.reasons || []).join(" \u2022 ")),
                    h("div", { class: "actions" }, h("button", {
                      class: "small",
                      onclick: async () => {
                        await api(`/api/boards/${b.id}/items`, { method: "POST", body: JSON.stringify({ clothingId: it.id }) });
                        await refreshActiveBoard();
                        toast("Item attached to board");
                      },
                    }, "Attach to board"))
                  )
                );
              })
            : [h("p", { class: "muted" }, "No matching wardrobe items found.")])
        );
      } catch (e) { showError("#board-error", e.message); }
    },
  }, "Find similar in wardrobe");

  box.replaceChildren(
    h(
      "div",
      { class: "split-head", style: "margin-bottom:0" },
      h("div", {}, h("h3", {}, b.name), b.description && h("p", { class: "muted", style: "margin:0" }, b.description)),
      h("button", { class: "small", onclick: () => { activeBoardId = null; renderBoardDetail(); } }, "Close board")
    ),

    h(
      "div",
      { class: "board-section" },
      h("h4", {}, "Inspiration images"),
      h("div", { class: "filters", style: "margin-bottom:0" }, imgFileInput, imgNoteInput, uploadBtn),
      (b.images && b.images.length)
        ? h(
            "div",
            { class: "grid" },
            b.images.map((img) =>
              h(
                "article",
                { class: "card" },
                h("img", { class: "card-photo", src: API_BASE + img.imageUrl, alt: img.note || "Inspiration image" }),
                h(
                  "div",
                  { class: "body" },
                  h("div", {}, img.note || h("span", { class: "muted" }, "No note")),
                  h(
                    "div",
                    { class: "actions" },
                    h("button", {
                      class: "small",
                      onclick: async () => {
                        const updatedNote = prompt("Edit image note:", img.note || "");
                        if (updatedNote === null) return;
                        await api(`/api/boards/${b.id}/images/${img.id}`, { method: "PUT", body: JSON.stringify({ note: updatedNote }) });
                        await refreshActiveBoard();
                      },
                    }, "Edit note"),
                    h("button", {
                      class: "small danger",
                      onclick: async () => {
                        await api(`/api/boards/${b.id}/images/${img.id}`, { method: "DELETE" });
                        await refreshActiveBoard();
                      },
                    }, "Remove")
                  )
                )
              )
            )
          )
        : h("p", { class: "muted" }, "No inspiration images uploaded yet.")
    ),

    h(
      "div",
      { class: "board-section" },
      h("h4", {}, "Notes"),
      h("div", { class: "filters", style: "margin-bottom:0" }, noteInput, addNoteBtn),
      (b.notes && b.notes.length)
        ? b.notes.map((n) =>
            h(
              "div",
              { class: "note-item" },
              h("span", {}, n.text),
              h("button", {
                class: "small danger",
                onclick: async () => {
                  await api(`/api/boards/${b.id}/notes/${n.id}`, { method: "DELETE" });
                  await refreshActiveBoard();
                },
              }, "Delete")
            )
          )
        : h("p", { class: "muted" }, "No notes yet.")
    ),

    h(
      "div",
      { class: "board-section" },
      h("h4", {}, "Associated wardrobe items"),
      h("div", { class: "filters", style: "margin-bottom:0" }, itemSel, attachItemBtn),
      (b.items && b.items.length)
        ? h(
            "div",
            { class: "grid" },
            b.items.map((raw) => {
              const i = normalizeItem(raw);
              return h(
                "article",
                { class: "card" },
                itemMediaElement(i),
                h(
                  "div",
                  { class: "body" },
                  h("div", { class: "name" }, itemName(i)),
                  h("div", { class: "muted" }, `${i.occasions.join(", ")}`),
                  h("div", { class: "actions" }, h("button", {
                    class: "small danger",
                    onclick: async () => {
                      await api(`/api/boards/${b.id}/items/${i.id}`, { method: "DELETE" });
                      await refreshActiveBoard();
                    },
                  }, "Detach"))
                )
              );
            })
          )
        : h("p", { class: "muted" }, "No wardrobe items attached yet.")
    ),

    h(
      "div",
      { class: "board-section" },
      h("h4", {}, "Associated saved outfits"),
      h("div", { class: "filters", style: "margin-bottom:0" }, outfitSel, attachOutfitBtn),
      (b.outfits && b.outfits.length)
        ? h(
            "div",
            { class: "grid" },
            b.outfits.map((o) =>
              h(
                "article",
                { class: "card outfit" },
                h(
                  "div",
                  { class: "body" },
                  h("div", { class: "name" }, o.name),
                  h("div", { class: "muted" }, (o.items || []).map((x) => `${x.color} ${x.subtype}`).join(" + ")),
                  h("div", { class: "actions" }, h("button", {
                    class: "small danger",
                    onclick: async () => {
                      await api(`/api/boards/${b.id}/outfits/${o.id}`, { method: "DELETE" });
                      await refreshActiveBoard();
                    },
                  }, "Detach"))
                )
              )
            )
          )
        : h("p", { class: "muted" }, "No saved outfits attached yet.")
    ),

    h(
      "div",
      { class: "board-section" },
      h("h4", {}, "Find similar items in your wardrobe"),
      h("div", { class: "filters", style: "margin-bottom:0" }, simType, simColor, simOcc, simBtn),
      simResults
    )
  );
}

// ---------- init ----------
async function init() {
  fill($("#i-type"), Object.keys(SUBTYPES));
  fill($("#i-subtype"), SUBTYPES.Top);
  fill($("#i-color"), Object.keys(COLORS));
  chips($("#i-occasions"), "occ", occasions);
  chips($("#i-seasons"), "sea", SEASONS);

  fill($("#f-type"), Object.keys(SUBTYPES), "All types");
  fill($("#f-subtype"), ALL_SUBTYPES, "All subtypes");
  fill($("#f-color"), Object.keys(COLORS), "All colors");
  fill($("#f-occasion"), occasions, "All occasions");
  fill($("#f-season"), SEASONS, "All seasons");
  fill($("#r-occasion"), occasions, "Any occasion");
  fill($("#r-season"), SEASONS, "Any season");
  fill($("#so-filter-occasion"), occasions, "All occasions");

  $("#i-type").addEventListener("change", (e) => fill($("#i-subtype"), SUBTYPES[e.target.value]));
  $("#f-type").addEventListener("change", (e) => fill($("#f-subtype"), SUBTYPES[e.target.value] || ALL_SUBTYPES, "All subtypes"));
  ["#f-search", "#f-type", "#f-subtype", "#f-color", "#f-occasion", "#f-season"].forEach((s) =>
    $(s).addEventListener("input", renderWardrobe)
  );

  function bindImagePicker(inputSelector, side) {
    $(inputSelector).addEventListener("change", (e) => {
      showError("#form-error", "");
      const file = e.target.files && e.target.files[0];
      if (!file) {
        if (side === "back") pendingBackFile = null;
        else pendingFrontFile = null;
        return;
      }
      const err = validateImageFile(file);
      if (err) {
        if (side === "back") pendingBackFile = null;
        else pendingFrontFile = null;
        e.target.value = "";
        return showError("#form-error", err);
      }
      clearPreviewUrl(side);
      const previewUrl = URL.createObjectURL(file);
      if (side === "back") {
        pendingBackFile = file;
        clearExistingBack = false;
        currentBackPreviewUrl = previewUrl;
      } else {
        pendingFrontFile = file;
        clearExistingFront = false;
        currentFrontPreviewUrl = previewUrl;
      }
      setFormImagePreview(side, previewUrl);
    });
  }

  bindImagePicker("#i-front-image", "front");
  bindImagePicker("#i-back-image", "back");

  $("#i-front-clear").addEventListener("click", () => {
    pendingFrontFile = null;
    clearExistingFront = true;
    clearPreviewUrl("front");
    $("#i-front-image").value = "";
    setFormImagePreview("front", "");
  });

  $("#i-back-clear").addEventListener("click", () => {
    pendingBackFile = null;
    clearExistingBack = true;
    clearPreviewUrl("back");
    $("#i-back-image").value = "";
    setFormImagePreview("back", "");
  });

  $("#ai-extract-btn").addEventListener("click", extractAttributesWithAi);
  $("#save-btn").addEventListener("click", saveItem);
  $("#cancel-btn").addEventListener("click", () => show("wardrobe"));
  $("#gen-btn").addEventListener("click", generate);
  $("#ai-inspired-btn").addEventListener("click", generateInspired);
  if ($("#gen-clear-anchors-btn")) {
    $("#gen-clear-anchors-btn").addEventListener("click", () => {
      document.querySelectorAll("input[name=gen-item]:checked").forEach((c) => { c.checked = false; });
      syncAnchorClearButton();
    });
  }
  $("#pin-connect-btn").addEventListener("click", connectPinterest);
  $("#pin-refresh-btn").addEventListener("click", refreshPinterestToken);
  $("#pin-disconnect-btn").addEventListener("click", disconnectPinterest);
  $("#pin-reload-boards-btn").addEventListener("click", loadPinterestBoards);
  $("#pin-board-select").addEventListener("change", (e) => {
    selectedPinterestBoardId = e.target.value;
    if ($("#boards-pin-select")) $("#boards-pin-select").value = selectedPinterestBoardId;
    renderBoardsPinterestPanel();
    loadSelectedBoardPins();
  });
  if ($("#boards-pin-connect-btn")) $("#boards-pin-connect-btn").addEventListener("click", connectPinterest);
  if ($("#boards-pin-load-btn")) $("#boards-pin-load-btn").addEventListener("click", loadPinterestBoards);
  if ($("#boards-pin-refresh-btn")) $("#boards-pin-refresh-btn").addEventListener("click", refreshPinterestToken);
  if ($("#boards-pin-disconnect-btn")) $("#boards-pin-disconnect-btn").addEventListener("click", disconnectPinterest);
  if ($("#boards-pin-use-btn")) $("#boards-pin-use-btn").addEventListener("click", openPinterestBoardExperience);
  if ($("#boards-pin-select")) {
    $("#boards-pin-select").addEventListener("change", (e) => {
      selectedPinterestBoardId = e.target.value;
      if ($("#pin-board-select")) $("#pin-board-select").value = selectedPinterestBoardId;
      renderBoardsPinterestPanel();
      if (selectedPinterestBoardId) {
        loadSelectedBoardPins();
      }
    });
  }
  window.addEventListener("message", (event) => {
    if (event.origin !== window.location.origin) return;
    if (event.data && event.data.type === "pinterest-oauth") {
      loadPinterestStatus({ fetchBoards: Boolean(event.data.ok) }).then(() => {
        if (event.data.ok) toast("Pinterest connected");
        else showError("#r-error", "Pinterest authorization was cancelled or failed.");
      });
    }
  });

  const jumpBtn = $("#jump-to-tabs-btn");
  if (jumpBtn) {
    jumpBtn.addEventListener("click", (e) => {
      e.preventDefault();
      if (currentView !== "dashboard") {
        show("dashboard");
      }
      const dest = $("#destinations");
      if (dest) {
        const reduced = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
        dest.scrollIntoView({ behavior: reduced ? "auto" : "smooth", block: "start" });
      }
    });
  }

  document.querySelectorAll(".tabs .tab").forEach((t) =>
    t.addEventListener("click", () => showOutfitTab(t.dataset.otab))
  );
  $("#so-new-btn").addEventListener("click", () => openSavedOutfitForm(null));
  $("#so-save-btn").addEventListener("click", saveCustomOutfit);
  $("#so-cancel-btn").addEventListener("click", closeSavedOutfitForm);
  $("#so-filter-occasion").addEventListener("change", () =>
    loadSavedOutfits().then(renderSavedOutfits).catch((e) => toast(e.message))
  );

  $("#occ-add-btn").addEventListener("click", addCustomOccasion);
  $("#b-create-btn").addEventListener("click", createBoard);

  const hp = $("#health");
  try {
    await api("/api/health");
    hp.textContent = "Backend connected";
    hp.className = "health ok";
  } catch {
    hp.textContent = "Backend offline";
    hp.className = "health bad";
  }

  initArchiveStageScroll();

  try {
    await Promise.all([loadItems(), loadOccasions(), loadSavedOutfits(), loadBoards(), loadRatings(), loadAiStatus(), loadPinterestStatus({ fetchBoards: false })]);
    archiveDataLoaded = true;
    archiveLoadFailed = false;
  } catch (e) {
    archiveDataLoaded = false;
    archiveLoadFailed = true;
    toast(e.message);
  }
  show("dashboard");
}
init();
