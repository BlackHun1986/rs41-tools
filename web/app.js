
(function () {
  const $ = (s, r) => (r || document).querySelector(s);
  const state = { flights: [], current: null, data: null, tab: "basic", axis: {}, _axisFlight: "",
    sync: { file: null, epoch: null, total: 0, poll: false }, busy: false, loadSeq: 0 };

  function fmt(v, n, u) {
    if (v === null || v === undefined || Number.isNaN(v)) return "—";
    const s = Number(v).toFixed(n);
    return u ? s + " " + u : s;
  }

  function setText(id, t) { const e = document.getElementById(id); if (e) e.textContent = t; }


  const Y_HEADROOM = 0.15;
  const Y_TIGHT = 0.30;
  const Y_TIGHT_MS = 60000;

  function resetYScales() { state.axis = {}; }

  function niceStep(span, ticks) {
    ticks = ticks || 5;
    if (!(span > 0) || !isFinite(span)) return 1;
    const raw = span / ticks;
    const exp = Math.floor(Math.log10(raw));
    const pow = Math.pow(10, exp);
    const frac = raw / pow;
    const nice = frac <= 1 ? 1 : frac <= 2 ? 2 : frac <= 5 ? 5 : 10;
    return nice * pow;
  }

  function niceYRange(dmin, dmax, yMin0) {
    if (dmin === dmax) { dmin -= 1; dmax += 1; }
    const pad = (dmax - dmin) * Y_HEADROOM;
    let lo = dmin - pad, hi = dmax + pad;
    if (yMin0 && dmin >= 0) lo = 0;
    const step = niceStep(hi - lo, 5);
    if (yMin0 && dmin >= 0) {
      lo = 0;
      hi = Math.ceil(hi / step) * step;
    } else {
      lo = Math.floor(lo / step) * step;
      hi = Math.ceil(hi / step) * step;
    }
    if (lo >= hi) hi = lo + step;
    return { ymin: lo, ymax: hi };
  }

  // Y축은 바로바로 줄이지 않는다. 데이터가 범위를 넘을 때만 넓히고,
  // 데이터가 범위의 ~30% 미만을 60초 넘게 쓰거나, 탭/비행이 바뀔 때만 줄인다.
  function stickyY(key, dmin, dmax, yMin0) {
    if (!state.axis) state.axis = {};
    const now = Date.now();
    const dataSpan = Math.max(dmax - dmin, 0);
    let cur = state.axis[key];
    if (!cur) {
      cur = Object.assign(niceYRange(dmin, dmax, yMin0), { tightSince: null });
    } else if (dmin < cur.ymin || dmax > cur.ymax) {
      const fresh = niceYRange(dmin, dmax, yMin0);
      cur = { ymin: Math.min(cur.ymin, fresh.ymin), ymax: Math.max(cur.ymax, fresh.ymax), tightSince: null };
    } else {
      const scaleSpan = cur.ymax - cur.ymin;
      const used = scaleSpan > 0 ? dataSpan / scaleSpan : 1;
      if (used < Y_TIGHT) {
        if (cur.tightSince == null) cur.tightSince = now;
        else if (now - cur.tightSince >= Y_TIGHT_MS) {
          cur = Object.assign(niceYRange(dmin, dmax, yMin0), { tightSince: null });
        }
      } else {
        cur.tightSince = null;
      }
    }
    state.axis[key] = cur;
    return cur;
  }

  // 그리기 전용 축소: 데이터는 전부 두고, 연속한 점 묶음마다 x/y 최소·최대 점만 순서대로 남긴다.
  // 시간 그래프는 픽셀당 최소/최대, 고도 프로파일은 외곽선이 그대로 보인다.
  // 시간 축 그래프: 이보다 긴(초) 빈틈은 끊어서 그린다.
  const GAP_SEC = 30;

  function decimate(pts, maxN) {
    const n = pts.length;
    if (n <= maxN) return pts;
    const buckets = Math.max(1, Math.floor(maxN / 4));
    const size = Math.ceil(n / buckets);
    const out = [];
    for (let s = 0; s < n; s += size) {
      const e = Math.min(n, s + size);
      let iy0 = s, iy1 = s, ix0 = s, ix1 = s;
      for (let i = s + 1; i < e; i++) {
        const p = pts[i];
        if (p.y < pts[iy0].y) iy0 = i;
        if (p.y > pts[iy1].y) iy1 = i;
        if (p.x < pts[ix0].x) ix0 = i;
        if (p.x > pts[ix1].x) ix1 = i;
      }
      const idx = [s, iy0, iy1, ix0, ix1, e - 1].sort((a, b) => a - b);
      for (let k = 0; k < idx.length; k++) if (k === 0 || idx[k] !== idx[k - 1]) out.push(pts[idx[k]]);
    }
    return out;
  }

  function isMobileView() { return !!(window.RS41View && window.RS41View.isMobile()); }

  // 시간 축 그래프에서 gapX(초)보다 긴 빈틈은 선으로 잇지 않는다 (EG 가 멈추면 평평한 선 대신 끊김).
  function splitGaps(pts, gapX) {
    if (!(gapX > 0) || pts.length < 2) return [pts];
    const out = [];
    let cur = [pts[0]];
    for (let i = 1; i < pts.length; i++) {
      if (pts[i].x - pts[i - 1].x > gapX) { out.push(cur); cur = []; }
      cur.push(pts[i]);
    }
    out.push(cur);
    return out;
  }

  function strokeSeries(ctx, pts, maxDraw, sx, sy, gapX) {
    const segs = splitGaps(pts, gapX);
    const total = pts.length || 1;
    ctx.beginPath();
    segs.forEach(seg => {
      if (!seg.length) return;
      const budget = Math.max(2, Math.floor(maxDraw * seg.length / total));
      const d = seg.length > budget ? decimate(seg, budget) : seg;
      d.forEach((p, i) => { if (i === 0) ctx.moveTo(sx(p.x), sy(p.y)); else ctx.lineTo(sx(p.x), sy(p.y)); });
      if (d.length === 1) ctx.lineTo(sx(d[0].x) + 1.5, sy(d[0].y));  // 외톨이 점도 보이게
    });
    ctx.stroke();
  }

  function gruanOn() {
    try { return localStorage.getItem("rs41_gruan") !== "0"; } catch (e) { return true; }
  }
  document.addEventListener("DOMContentLoaded", () => {
    const cb = document.getElementById("gruan-on");
    if (!cb) return;
    cb.checked = gruanOn();
    cb.addEventListener("change", () => {
      try { localStorage.setItem("rs41_gruan", cb.checked ? "1" : "0"); } catch (e) {}
      if (state.data) { resetYScales(); renderBasicCharts(state.data); }
    });
  });

  function drawChart(canvas, series, opts) {
    // 모바일 화면에서 접어 둔(display:none) 그래프는 그리지 않는다. 보일 때 다시 그린다.
    if (!canvas || (isMobileView() && canvas.offsetParent === null)) return;
    const ctx = canvas.getContext("2d");
    const dpr = window.devicePixelRatio || 1;
    const w = canvas.clientWidth, h = canvas.clientHeight;
    canvas.width = Math.max(1, Math.floor(w * dpr));
    canvas.height = Math.max(1, Math.floor(h * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    ctx.fillStyle = "#fff";
    ctx.fillRect(0, 0, w, h);
    const pad = { l: 48, r: 12, t: 16, b: 32 };
    const iw = w - pad.l - pad.r, ih = h - pad.t - pad.b;
    const overlay = Array.isArray(series) && series.length && series[0] && Array.isArray(series[0].points);
    const groupsIn = overlay
      ? series.map(s => ({
          pts: (s.points || []).filter(p => Number.isFinite(p.x) && Number.isFinite(p.y)),
          color: s.color, label: s.label
        }))
      : [{ pts: series.filter(p => Number.isFinite(p.x) && Number.isFinite(p.y)), color: null, label: "" }];
    const pts = [];
    groupsIn.forEach(g => { for (let i = 0; i < g.pts.length; i++) pts.push(g.pts[i]); });
    if (!pts.length) {
      ctx.fillStyle = "#5c6b7a";
      ctx.font = "13px sans-serif";
      ctx.fillText((opts && opts.emptyText) || "데이터 없음", pad.l, h / 2);
      return;
    }
    // 수만 개 점에서도 스택이 넘치지 않게 반복문으로 범위를 구한다 (축 범위는 전체 데이터 기준).
    let xmin = Infinity, xmax = -Infinity, dmin = Infinity, dmax = -Infinity;
    for (let i = 0; i < pts.length; i++) {
      const p = pts[i];
      if (p.x < xmin) xmin = p.x;
      if (p.x > xmax) xmax = p.x;
      if (p.y < dmin) dmin = p.y;
      if (p.y > dmax) dmax = p.y;
    }
    if (xmin === xmax) { xmin -= 1; xmax += 1; }
    const xpad = (xmax - xmin) * 0.05;
    xmin -= xpad; xmax += xpad;
    const y0 = !!(opts && opts.yMin0);
    const key = (opts && opts.scaleKey) || canvas.id || "chart";
    const sticky = stickyY(key, dmin, dmax, y0);
    let ymin = sticky.ymin, ymax = sticky.ymax;
    const sx = x => pad.l + (x - xmin) / (xmax - xmin) * iw;
    const sy = y => pad.t + ih - (y - ymin) / (ymax - ymin) * ih;
    ctx.strokeStyle = "#eeeeee";
    ctx.lineWidth = 1;
    ctx.fillStyle = "#667";
    ctx.font = "11px sans-serif";
    const yt = 5;
    for (let i = 0; i <= yt; i++) {
      const yv = ymin + (ymax - ymin) * i / yt;
      const y = sy(yv);
      ctx.beginPath(); ctx.moveTo(pad.l, y); ctx.lineTo(pad.l + iw, y); ctx.stroke();
      ctx.textAlign = "right"; ctx.textBaseline = "middle";
      const yspan = ymax - ymin;
      const ydig = opts && opts.yInt ? 0 : (yspan < 0.05 ? 4 : yspan < 0.5 ? 3 : yspan < 5 ? 2 : 1);
      ctx.fillText(yv.toFixed(ydig), pad.l - 6, y);
    }
    const xt = 5;
    for (let i = 0; i <= xt; i++) {
      const xv = xmin + (xmax - xmin) * i / xt;
      const x = sx(xv);
      ctx.beginPath(); ctx.moveTo(x, pad.t); ctx.lineTo(x, pad.t + ih); ctx.stroke();
      ctx.textAlign = "center"; ctx.textBaseline = "top";
      let label = xv.toFixed(opts && opts.xInt ? 0 : 1);
      if (opts && opts.xTime) {
        const d = new Date(xv * 1000);
        label = isNaN(d) ? label : d.toISOString().substr(11, 8);
      }
      ctx.fillText(label, x, pad.t + ih + 6);
    }
    ctx.strokeStyle = "#444";
    ctx.strokeRect(pad.l, pad.t, iw, ih);
    const colors = opts && opts.colors ? opts.colors : ["#1f4e8c", "#d35400"];
    // 작은 화면(모바일 화면)에서는 더 성기게 그린다. 데이터는 그대로 둔다.
    const maxDraw = isMobileView() ? Math.max(200, Math.floor(iw * 2)) : Math.max(400, Math.floor(iw * 4));
    const gapX = opts && opts.gapX != null ? opts.gapX : (opts && opts.xTime ? GAP_SEC : 0);
    if (overlay) {
      groupsIn.forEach((g) => {
        if (!g.pts.length) return;
        ctx.strokeStyle = g.color || colors[0];
        ctx.lineWidth = 2;
        strokeSeries(ctx, g.pts, maxDraw, sx, sy, gapX);
      });
      if (opts && opts.legend) {
        let lx = pad.l + 8, ly = pad.t + 12;
        ctx.font = "11px sans-serif";
        ctx.textAlign = "left";
        ctx.textBaseline = "middle";
        groupsIn.forEach(g => {
          if (!g.label) return;
          ctx.fillStyle = g.color || colors[0];
          ctx.fillRect(lx, ly - 3, 12, 3);
          ctx.fillStyle = "#333";
          ctx.fillText(g.label, lx + 16, ly);
          lx += ctx.measureText(g.label).width + 36;
        });
      }
    } else {
      const groups = opts && opts.split ? [pts.filter(p => !p.down), pts.filter(p => p.down)] : [pts];
      groups.forEach((g, gi) => {
        if (!g.length) return;
        ctx.strokeStyle = colors[gi] || colors[0];
        ctx.lineWidth = 2;
        strokeSeries(ctx, g, maxDraw, sx, sy, gapX);
      });
    }
    ctx.fillStyle = "#333";
    ctx.font = "11px sans-serif";
    ctx.textAlign = "center";
    if (opts && opts.xlabel) ctx.fillText(opts.xlabel, pad.l + iw / 2, h - 8);
  }

  function drawMap(canvas, pts, emptyText) {
    if (!canvas || (isMobileView() && canvas.offsetParent === null)) return;
    const ctx = canvas.getContext("2d");
    const dpr = window.devicePixelRatio || 1;
    const w = canvas.clientWidth, h = canvas.clientHeight;
    canvas.width = Math.max(1, Math.floor(w * dpr));
    canvas.height = Math.max(1, Math.floor(h * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#eef4ea";
    ctx.fillRect(0, 0, w, h);
    const valid = pts.filter(p => Number.isFinite(p.lat) && Number.isFinite(p.lon));
    if (valid.length < 1) {
      ctx.fillStyle = "#5c6b7a"; ctx.font = "13px sans-serif";
      ctx.fillText(emptyText || "위치 데이터 없음", 16, h / 2);
      return;
    }
    let minLa = Infinity, maxLa = -Infinity, minLo = Infinity, maxLo = -Infinity;
    for (let i = 0; i < valid.length; i++) {
      const p = valid[i];
      if (p.lat < minLa) minLa = p.lat;
      if (p.lat > maxLa) maxLa = p.lat;
      if (p.lon < minLo) minLo = p.lon;
      if (p.lon > maxLo) maxLo = p.lon;
    }
    if (maxLa === minLa) { minLa -= 0.01; maxLa += 0.01; }
    if (maxLo === minLo) { minLo -= 0.01; maxLo += 0.01; }
    const pad = 16;
    const midLa = (minLa + maxLa) / 2;
    const xspan = (maxLo - minLo) * Math.cos(midLa * Math.PI / 180);
    const yspan = (maxLa - minLa);
    const scale = Math.min((w - pad * 2) / Math.max(xspan, 1e-6), (h - pad * 2) / Math.max(yspan, 1e-6));
    const cx = (minLo + maxLo) / 2, cy = (minLa + maxLa) / 2;
    const X = lo => w / 2 + (lo - cx) * Math.cos(midLa * Math.PI / 180) * scale;
    const Y = la => h / 2 - (la - cy) * scale;
    ctx.strokeStyle = "#1f4e8c";
    ctx.lineWidth = 2;
    ctx.beginPath();
    const path = valid.length > 4000 ? decimate(valid.map(p => ({ x: p.lon, y: p.lat })), 4000).map(q => ({ lon: q.x, lat: q.y })) : valid;
    path.forEach((p, i) => { if (i === 0) ctx.moveTo(X(p.lon), Y(p.lat)); else ctx.lineTo(X(p.lon), Y(p.lat)); });
    ctx.stroke();
    const last = valid[valid.length - 1];
    const first = valid[0];
    ctx.fillStyle = "#1a7f4f";
    ctx.beginPath(); ctx.arc(X(first.lon), Y(first.lat), 4, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = "#c0392b";
    ctx.beginPath(); ctx.arc(X(last.lon), Y(last.lat), 5, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = "#333";
    ctx.font = "11px sans-serif";
    ctx.fillText("출발", X(first.lon) + 8, Y(first.lat) - 6);
    ctx.fillText("현재", X(last.lon) + 8, Y(last.lat) - 6);
  }

  function burstIndex(points) {
    let im = 0, a = -1e99;
    points.forEach((p, i) => { if (Number.isFinite(p.alt) && p.alt >= a) { a = p.alt; im = i; } });
    return im;
  }

  function unixOf(ts) {
    if (!ts) return NaN;
    const t = Date.parse(ts);
    return isNaN(t) ? NaN : t / 1000;
  }

  // 점마다 시각을 한 번만 파싱해 둔다 (매 렌더마다 Date.parse 를 수만 번 하지 않게).
  function tOf(p) {
    if (p._t === undefined) p._t = unixOf(p.timestamp);
    return p._t;
  }



  const TAB_KEY = "rs41.viewer.tab";
  const TABS = ["basic", "eg1", "eg2", "eg3", "eg-all", "scanner"];
  const EG_FIELDS = [
    { key: "gas_ppb", name: "가스 농도", unit: "ppb", prec: 1, prominent: true },
    { key: "voltage_v", name: "가스 센서 전압", unit: "V", prec: 6 },
    { key: "battery_v", name: "배터리", unit: "V", prec: 2 },
    { key: "internal_temp_c", name: "내부 온도", unit: "°C", prec: 2 },
    { key: "sensor_temp_c", name: "센서 온도", unit: "°C", prec: 2 }
  ];
  const EG_COLORS = ["#1f4e8c", "#c0392b", "#1e8449"];

  function validTab(t) { return TABS.indexOf(t) >= 0 ? t : "basic"; }

  function readStoredTab() {
    const h = (location.hash || "").replace(/^#/, "").trim();
    if (h === "eg" || h === "egall") return "eg-all";
    if (h === "scan") return "scanner";
    if (validTab(h) !== "basic" || h === "basic") {
      if (h) return validTab(h);
    }
    try { return validTab(localStorage.getItem(TAB_KEY) || "basic"); } catch (e) { return "basic"; }
  }

  function setTab(tab, persist) {
    tab = validTab(tab);
    if (tab !== state.tab) resetYScales();
    state.tab = tab;
    document.querySelectorAll(".tabbar [role=tab]").forEach(btn => {
      const on = btn.getAttribute("data-tab") === tab;
      btn.setAttribute("aria-selected", on ? "true" : "false");
    });
    document.querySelectorAll(".tab-panel").forEach(p => {
      p.hidden = p.id !== ("panel-" + tab);
    });
    if (persist !== false) {
      try { localStorage.setItem(TAB_KEY, tab); } catch (e) {}
      const hash = "#" + tab;
      if (location.hash !== hash) {
        if (history.replaceState) history.replaceState(null, "", hash);
        else location.hash = hash;
      }
    }
    // hidden 캔버스는 크기가 0이라, 보여질 때 다시 그린다.
    requestAnimationFrame(() => {
      if (state.data) {
        if (tab === "basic") renderBasicCharts(state.data);
        if (tab === "eg1" || tab === "eg2" || tab === "eg3") drawEgModuleCharts(parseInt(tab.slice(2), 10), state.data);
        if (tab === "eg-all") drawEgAllCharts(state.data);
      }
      window.dispatchEvent(new Event("resize"));
    });
  }

  function bindTabs() {
    document.querySelectorAll(".tabbar [role=tab]").forEach(btn => {
      btn.addEventListener("click", () => setTab(btn.getAttribute("data-tab")));
    });
    window.addEventListener("hashchange", () => setTab(readStoredTab(), false));
  }

  function latestEg(data, idx) {
    const pts = (data && data.points) || [];
    for (let i = pts.length - 1; i >= 0; i--) {
      const mods = pts[i].eg_modules || [];
      const m = mods[idx - 1];
      if (m && m.has) return m;
    }
    const st = (data && data.status && data.status.eg_modules) || [];
    const m = st[idx - 1];
    return (m && m.has) ? m : null;
  }

  // 모듈 탭/카드는 그 번호가 최소 몇 프레임 이상 들어왔을 때만 보인다 (잡음 한두 프레임으로 생기지 않게).
  const EG_MIN_FRAMES = 5;
  // 서버가 반복(이어 쓴) XDATA 로 표시한 행 (T-14). 그 행의 EG 값은 이미 빠져 있다.
  function isStale(p) { return !!(p && (p.xstale || p.xdata_stale)); }
  function staleCount(data) {
    const pts = (data && data.points) || [];
    let n = 0;
    for (let i = 0; i < pts.length; i++) if (isStale(pts[i])) n++;
    return n;
  }
  function moduleHasData(data, idx) {
    const pts = (data && data.points) || [];
    const need = Math.min(EG_MIN_FRAMES, Math.max(1, pts.length));
    let n = 0;
    for (let i = pts.length - 1; i >= 0; i--) {
      const m = pts[i].eg_modules && pts[i].eg_modules[idx - 1];
      if (m && m.has && ++n >= need) return true;
    }
    return false;
  }

  function renderEgModule(idx, data) {
    const panel = document.getElementById("panel-eg" + idx);
    if (!panel) return;
    const has = moduleHasData(data, idx);
    if (!has) {
      panel.innerHTML = '<div class="eg-empty">데이터 없음 — EG 모듈 ' + idx + ' 신호가 아직 없습니다</div>';
      return;
    }
    const last = latestEg(data, idx) || {};
    const daisy = (last.daisy_index != null) ? last.daisy_index : idx;
    let html = '<h2 class="eg-head">EG 모듈 ' + idx + '</h2>';
    html += '<div class="eg-sub">XDATA 기기 0x4C · 데이지체인 번호 ' + daisy + (last.count != null ? ' · 카운트 ' + last.count : "") + '</div>';
    const nStale = staleCount(data);
    if (nStale) html += '<div class="eg-sub xstale-note">반복 패킷 ' + nStale + '행 제외 (같은 헥스·카운트가 그대로 이어진 기록 — EG 가 실제로 멈춘 구간은 그래프가 끊깁니다)</div>';
    html += '<div class="status-grid">';
    EG_FIELDS.forEach(f => {
      const cls = f.prominent ? "stat stat-highlight" : "stat";
      html += '<div class="' + cls + '"><div class="k">' + f.name + (f.unit ? " (" + f.unit + ")" : "") +
        '</div><div class="v">' + fmt(last[f.key], f.prec, f.unit) + "</div>";
      if (f.key === "gas_ppb" && Number.isFinite(last.gas_ppb) && last.gas_ppb < 0) {
        html += '<div class="hint">계산값이 0보다 작습니다</div>';
      }
      html += "</div>";
    });
    html += "</div>";
    html += '<section class="card"><h2>시간 추이</h2><div class="trend-grid">';
    EG_FIELDS.forEach((f, i) => {
      html += '<div class="trend"><h3>' + f.name + (f.unit ? " (" + f.unit + ")" : "") +
        '</h3><canvas id="c-eg' + idx + '-' + i + '"></canvas></div>';
    });
    html += "</div></section>";
    html += '<section class="card eg-recent"><h2>최근 값</h2><div class="table-wrap"><table class="eg-table"><thead><tr>';
    html += "<th>시각</th><th>프레임</th><th>카운트</th>";
    EG_FIELDS.forEach(f => { html += "<th>" + f.name + (f.unit ? " (" + f.unit + ")" : "") + "</th>"; });
    html += "</tr></thead><tbody>";
    const pts = (data.points || []).filter(p => p.eg_modules && p.eg_modules[idx - 1] && p.eg_modules[idx - 1].has);
    const recent = pts.slice(-40).reverse();
    if (!recent.length) {
      html += '<tr><td colspan="7" class="empty">값이 아직 없습니다.</td></tr>';
    } else {
      recent.forEach(p => {
        const m = p.eg_modules[idx - 1];
        html += "<tr><td>" + escapeHtml(p.timestamp || "") + "</td><td>" + (p.frame != null ? p.frame : "") +
          "</td><td>" + (m.count != null ? m.count : "—") + "</td>";
        EG_FIELDS.forEach(f => { html += "<td>" + fmt(m[f.key], f.prec) + "</td>"; });
        html += "</tr>";
      });
    }
    html += "</tbody></table></div></section>";
    panel.innerHTML = html;
    if (state.tab === "eg" + idx) drawEgModuleCharts(idx, data);
  }

  function drawEgModuleCharts(idx, data) {
    const pts = data.points || [];
    EG_FIELDS.forEach((f, i) => {
      const cv = document.getElementById("c-eg" + idx + "-" + i);
      if (!cv) return;
      const series = pts.filter(p => p.eg_modules && p.eg_modules[idx - 1] && p.eg_modules[idx - 1].has &&
        Number.isFinite(p.eg_modules[idx - 1][f.key]) && Number.isFinite(tOf(p)))
        .map(p => ({ x: tOf(p), y: p.eg_modules[idx - 1][f.key] }));
      drawChart(cv, series, { xlabel: "시각 (UTC)", xTime: true, colors: [EG_COLORS[(idx - 1) % 3]], emptyText: "아직 값 없음" });
    });
  }

  function renderEgAll(data) {
    const panel = document.getElementById("panel-eg-all");
    if (!panel) return;
    const present = [1, 2, 3].filter(i => moduleHasData(data, i));
    if (!present.length) {
      panel.innerHTML = '<div class="eg-empty">데이터 없음 — EG 모듈 신호가 아직 없습니다</div>';
      return;
    }
    let html = '<h2 class="eg-head">전체 EG 비교</h2>';
    html += '<div class="eg-sub">모듈 ' + present.join(", ") + " 의 같은 항목을 겹쳐 봅니다.</div>";
    html += '<section class="card"><h2>최신 값</h2><div class="table-wrap"><table class="eg-compare"><thead><tr><th>항목</th>';
    present.forEach(i => { html += "<th>EG " + i + "</th>"; });
    html += "</tr></thead><tbody>";
    html += "<tr><td>데이지체인 번호</td>";
    present.forEach(i => {
      const m = latestEg(data, i) || {};
      html += "<td>" + (m.daisy_index != null ? m.daisy_index : "—") + "</td>";
    });
    html += "</tr>";
    EG_FIELDS.forEach(f => {
      html += "<tr><td>" + f.name + (f.unit ? " (" + f.unit + ")" : "") + "</td>";
      present.forEach(i => {
        const m = latestEg(data, i) || {};
        html += "<td>" + fmt(m[f.key], f.prec, f.unit) + "</td>";
      });
      html += "</tr>";
    });
    html += "</tbody></table></div></section>";
    html += '<section class="card"><h2>시간 추이 (겹쳐 보기)</h2><div class="trend-grid">';
    EG_FIELDS.forEach((f, i) => {
      html += '<div class="trend"><h3>' + f.name + (f.unit ? " (" + f.unit + ")" : "") +
        '</h3><canvas id="c-egall-' + i + '"></canvas></div>';
    });
    html += "</div></section>";
    panel.innerHTML = html;
    if (state.tab === "eg-all") drawEgAllCharts(data);
  }

  function drawEgAllCharts(data) {
    const pts = data.points || [];
    EG_FIELDS.forEach((f, i) => {
      const cv = document.getElementById("c-egall-" + i);
      if (!cv) return;
      const multi = [1, 2, 3].map(idx => ({
        label: "EG " + idx,
        color: EG_COLORS[idx - 1],
        points: pts.filter(p => p.eg_modules && p.eg_modules[idx - 1] && p.eg_modules[idx - 1].has &&
          Number.isFinite(p.eg_modules[idx - 1][f.key]) && Number.isFinite(tOf(p)))
          .map(p => ({ x: tOf(p), y: p.eg_modules[idx - 1][f.key] }))
      })).filter(s => s.points.length);
      if (!multi.length) {
        drawChart(cv, [], { emptyText: "아직 값 없음" });
        return;
      }
      drawChart(cv, multi, { xlabel: "시각 (UTC)", xTime: true, overlay: true, legend: true, emptyText: "아직 값 없음" });
    });
  }

  function renderEgPanels(data) {
    renderEgModule(1, data);
    renderEgModule(2, data);
    renderEgModule(3, data);
    renderEgAll(data);
  }

  function renderBasicCharts(data) {
    const st = data.status || {};
    const pts = data.points || [];
    const ib = burstIndex(pts);
    const noAlt = state.nogps ? "GPS 없음 — 고도 데이터 없음" : "데이터 없음";
    const tseries = [], hseries = [], aseries = [];
    for (let i = 0; i < pts.length; i++) {
      const p = pts[i], down = i > ib;
      if (!Number.isFinite(p.alt)) continue;
      if (Number.isFinite(p.temp)) tseries.push({ x: p.temp, y: p.alt, down });
      if (Number.isFinite(p.humidity)) hseries.push({ x: p.humidity, y: p.alt, down });
      const t = tOf(p);
      if (Number.isFinite(t)) aseries.push({ x: t, y: p.alt, down });
    }
    const cTemp = $("#c-temp"), cHum = $("#c-hum"), cTime = $("#c-time"), cMap = $("#c-map");
    if (!cTemp) return;
    // GRUAN-style 보정선: 원시(파랑) + 보정(빨강) 겹쳐 그리기. 보정값이 없거나 끄면 기존 그대로.
    const gOn = data.gruan_display === true && gruanOn() && pts.some(p => Number.isFinite(p.t_corr) || Number.isFinite(p.rh_corr));
    if (gOn) {
      const prof = (key) => pts.filter(p => Number.isFinite(p.alt) && Number.isFinite(p[key])).map(p => ({ x: p[key], y: p.alt }));
      const pair = (rawKey, corrKey) => [
        { points: prof(rawKey), color: "#1f4e8c", label: "원시" },
        { points: prof(corrKey), color: "#c0392b", label: "GRUAN 보정" }];
      drawChart(cTemp, pair("temp", "t_corr"), { xlabel: "온도 (°C)", yMin0: true, overlay: true, legend: true, emptyText: noAlt });
      drawChart(cHum, pair("humidity", "rh_corr"), { xlabel: "상대습도 (%)", yMin0: true, overlay: true, legend: true, emptyText: noAlt });
    } else {
      drawChart(cTemp, tseries, { xlabel: "온도 (°C)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
      drawChart(cHum, hseries, { xlabel: "상대습도 (%)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
    }
    drawChart(cTime, aseries, { xlabel: "시각 (UTC)", yMin0: true, xTime: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
    drawMap(cMap, pts, state.nogps ? "GPS 없음 — 위치 데이터 없음" : "위치 데이터 없음");
    const trend = (key) => pts.filter(p => Number.isFinite(p[key]) && Number.isFinite(tOf(p)))
      .map(p => ({ x: tOf(p), y: p[key] }));
    const tOpts = (label) => ({ xlabel: label, xTime: true, colors: ["#1f4e8c"], emptyText: "아직 값 없음" });
    if (gOn) {
      const two = (a, b) => [{ points: trend(a), color: "#1f4e8c", label: "원시" }, { points: trend(b), color: "#c0392b", label: "GRUAN 보정" }];
      drawChart($("#c-t-time"), two("temp", "t_corr"), { xlabel: "시각 (UTC)", xTime: true, legend: true, emptyText: "아직 값 없음" });
      drawChart($("#c-rh-time"), two("humidity", "rh_corr"), { xlabel: "시각 (UTC)", xTime: true, legend: true, emptyText: "아직 값 없음" });
    } else {
      drawChart($("#c-t-time"), trend("temp"), tOpts("시각 (UTC)"));
      drawChart($("#c-rh-time"), trend("humidity"), tOpts("시각 (UTC)"));
    }
    drawChart($("#c-batt-time"), trend("batt"), tOpts("시각 (UTC)"));
  }

  function render(data) {
    state.data = data;
    const sig = (state.current || "") + "|" + ((data.status && data.status.serial) || "");
    if (state._axisFlight !== sig) {
      state._axisFlight = sig;
      resetYScales();
    }
    const st = data.status || {};
    setText("v-serial", st.serial || "—");
    setText("v-freq", st.freq_mhz != null ? Number(st.freq_mhz).toFixed(3) + " MHz" : "—");
    setText("v-frame", st.frame != null ? String(st.frame) : "—");
    setText("v-time", st.last_frame || "—");
    setText("v-snr", st.snr != null ? Number(st.snr).toFixed(1) + " dB" : "—");
    setText("v-alt", fmt(st.alt, 1, "m"));
    setText("v-temp", fmt(st.temp, 1, "°C"));
    setText("v-rh", fmt(st.humidity, 1, "%"));
    {
      // 마지막 프레임의 보정값 (프레임마다 빠질 수 있어 최근 값으로)
      const pl = data.points || [];
      let g = null;
      for (let i = pl.length - 1; i >= 0 && i >= pl.length - 30; i--) if (Number.isFinite(pl[i].t_corr) || Number.isFinite(pl[i].sun_el)) { g = pl[i]; break; }
      let gt = "—";
      if (g) {
        const sun = Number.isFinite(g.sun_el) ? "태양 " + g.sun_el.toFixed(0) + "°" : "";
        if (Number.isFinite(g.dt_rad) && g.dt_rad > 0) gt = fmt(g.t_corr, 2, "°C") + " (−" + g.dt_rad.toFixed(2) + " K) " + sun;
        else if (Number.isFinite(g.t_corr)) gt = "야간 · 보정 0 " + sun;
        else gt = sun || "—";
        if (Number.isFinite(g.rh_corr)) gt += " · RH " + g.rh_corr.toFixed(1) + "%";
      }
      setText("v-gruan", gt);
      const show = data.gruan_display === true;  // 설정 gruan_display=1 일 때만 보인다 (기본 숨김)
      const sgEl = $("#stat-gruan"), tgEl = $("#gruan-toggle");
      if (sgEl) sgEl.style.display = show ? "" : "none";
      if (tgEl) tgEl.style.display = show ? "block" : "none";
    }
    setText("v-pres", fmt(st.pressure, 1, "hPa"));
    setText("v-batt", fmt(st.batt, 1, "V"));
    const hasData = st.has_data !== false && (st.serial || st.frame != null);
    const gpsOk = hasData && st.gps_valid === true;
    const sats = (st.sats != null && st.sats >= 0) ? st.sats : 0;
    setText("v-sats", hasData ? String(sats) + "개" : "—");
    setText("v-gps", !hasData ? "—" : (gpsOk ? "수신 중" : "GPS 없음"));
    const sg = $("#stat-gps");
    if (sg) { sg.classList.toggle("gps-bad", hasData && !gpsOk); sg.classList.toggle("gps-ok", gpsOk); }
    const banner = $("#gps-banner");
    if (banner) {
      if (!hasData) {
        banner.hidden = true;
      } else if (gpsOk) {
        banner.hidden = false;
        banner.className = "gps-banner ok";
        setText("gps-title", "GPS 수신 중 (위성 " + sats + "개)");
        setText("gps-sub", "");
      } else {
        banner.hidden = false;
        banner.className = "gps-banner nogps";
        setText("gps-title", "GPS 수신 안 됨 (위성 " + sats + "개)");
        setText("gps-sub", "위치·고도 없이 온도·습도·배터리 등만 수신 중입니다. 존데를 하늘이 트인 창가나 야외로 옮기면 몇 분 안에 GPS 를 잡고 이 표시가 사라집니다.");
      }
    }
    state.nogps = hasData && !gpsOk;
    setText("v-pos", (st.lat != null && st.lon != null)
      ? Number(st.lat).toFixed(5) + ", " + Number(st.lon).toFixed(5) : "—");
    const badge = $("#live-badge");
    if (st.live || st.source === "udp") badge.classList.add("live");
    else badge.classList.remove("live");
    setText("live-label", st.live || st.source === "udp" ? "LIVE" : (st.source || "CSV"));
    const osm = $("#osm-link");
    if (st.lat != null && st.lon != null) {
      osm.href = "https://www.openstreetmap.org/?mlat=" + st.lat + "&mlon=" + st.lon + "#map=13/" + st.lat + "/" + st.lon;
      osm.style.visibility = "visible";
    } else {
      osm.style.visibility = "hidden";
    }

    renderMobileSummary(data, gpsOk, hasData, sats);
    renderBasicCharts(data);
    renderEgPanels(data);

    const pts = data.points || [];
    const tb = $("#frames");
    const recent = pts.slice(-40).reverse();
    tb.innerHTML = recent.map(p =>
      '<tr' + (p.gps_valid === false ? ' class="nogps"' : '') + "><td>" + escapeHtml(p.timestamp || "") + "</td><td>" + (p.frame != null ? p.frame : "") +
      "</td><td>" + (p.gps_valid === false ? "없음" : "정상") +
      "</td><td>" + fmt(p.alt, 1) + "</td><td>" + fmt(p.temp, 1) + "</td><td>" + fmt(p.humidity, 1) +
      "</td><td>" + fmt(p.pressure, 1) + "</td><td>" + fmt(p.batt, 1) + "</td><td>" + escapeHtml(p.xdata_ids || "") +
      (isStale(p) ? ' <span class="xstale" title="직전과 똑같은 EG 패킷(옛 수신기가 이어 쓴 값)이라 그래프에서 뺐습니다">반복·제외</span>' : "") + "</td></tr>"
    ).join("");

    const dl = $("#dl");
    if (data.file) {
      dl.href = "/api/download?file=" + encodeURIComponent(data.file);
      dl.style.display = "inline-block";
      const dg = $("#dl-gruan");
      if (dg && data.gruan_display === true && /\.csv$/i.test(data.file) && (data.points || []).some(p => Number.isFinite(p.t_corr))) {
        dg.href = "/api/download?gruan=1&file=" + encodeURIComponent(data.file);
        dg.style.display = "inline-block";
      } else if (dg) dg.style.display = "none";
    }
  }

  // 모바일 화면 요약 카드 (PC 화면에서는 CSS 로 숨겨져 있다)
  function renderMobileSummary(data, gpsOk, hasData, sats) {
    if (!document.getElementById("m-summary")) return;
    const st = data.status || {};
    setText("m-serial", st.serial || "—");
    setText("m-frame", st.frame != null ? String(st.frame) : "—");
    let tLabel = "—", ago = "";
    const t = unixOf(st.last_frame);
    if (Number.isFinite(t)) {
      const d = new Date(t * 1000);
      const p2 = n => String(n).padStart(2, "0");
      tLabel = p2(d.getHours()) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds());
      const s = Math.round(Date.now() / 1000 - t);
      ago = s < 0 ? "" : s < 90 ? s + "초 전" : s < 5400 ? Math.round(s / 60) + "분 전" : Math.round(s / 3600) + "시간 전";
    }
    setText("m-time", tLabel);
    setText("m-ago", ago);
    setText("m-temp", fmt(st.temp, 1, "°C"));
    setText("m-rh", fmt(st.humidity, 1, "%"));
    const card = document.getElementById("m-gps-card");
    if (card) {
      card.classList.toggle("gps-bad", hasData && !gpsOk);
      card.classList.toggle("gps-ok", gpsOk);
    }
    setText("m-alt", !hasData ? "—" : (gpsOk ? fmt(st.alt, 0, "m") : "GPS 없음"));
    setText("m-gps", !hasData ? "—" : (gpsOk ? "GPS 수신 중 · 위성 " + sats + "개" : "고도·위치 없음 · 위성 " + sats + "개"));
    const box = document.getElementById("m-eg");
    if (!box) return;
    const mods = [1, 2, 3].filter(i => moduleHasData(data, i));
    box.innerHTML = mods.map(i => {
      const m = latestEg(data, i) || {};
      return '<button type="button" class="m-eg-card" data-eg="' + i + '">' +
        '<div class="t"><span>EG 모듈 ' + i + '</span><span class="go">그래프 보기 ›</span></div>' +
        '<div class="ppb">' + fmt(m.gas_ppb, 1) + '<small>ppb</small></div>' +
        '<div class="row"><span><b>배터리</b>' + fmt(m.battery_v, 2, "V") + '</span>' +
        '<span><b>센서 온도</b>' + fmt(m.sensor_temp_c, 1, "°C") + '</span>' +
        '<span><b>내부 온도</b>' + fmt(m.internal_temp_c, 1, "°C") + '</span></div></button>';
    }).join("");
    box.querySelectorAll("[data-eg]").forEach(b => {
      b.onclick = () => { setTab("eg" + b.getAttribute("data-eg")); window.scrollTo(0, 0); };
    });
  }

  function bindViewToggle() {
    const btn = document.getElementById("view-toggle");
    const more = document.getElementById("m-more-btn");
    const label = () => {
      const mob = isMobileView();
      if (btn) {
        btn.textContent = mob ? "PC 화면" : "모바일 화면";
        btn.title = mob ? "PC 화면으로 보기" : "모바일 화면으로 보기";
      }
      if (more) {
        const open = document.documentElement.classList.contains("m-more");
        more.textContent = open ? "상세 정보 접기" : "상세 정보 · 그래프 더 보기";
        more.setAttribute("aria-expanded", open ? "true" : "false");
      }
    };
    const redraw = () => requestAnimationFrame(() => {
      resetYScales();
      if (state.data) render(state.data);
      window.dispatchEvent(new Event("resize"));
    });
    if (btn) btn.addEventListener("click", () => {
      window.RS41View.set(isMobileView() ? "pc" : "mobile");
      label();
      redraw();
    });
    if (more) more.addEventListener("click", () => {
      document.documentElement.classList.toggle("m-more");
      label();
      redraw();
    });
    label();
  }

  function escapeHtml(s) {
    return String(s || "").replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
  }

  function renderFlights(flights) {
    state.flights = flights || [];
    const ul = $("#flights");
    if (!state.flights.length) {
      ul.innerHTML = '<li class="empty">CSV 파일이 없습니다.</li>';
      return;
    }
    ul.innerHTML = state.flights.map(f =>
      "<li><button data-file=\"" + escapeHtml(f.file) + "\" class=\"" +
      (state.current === f.file ? "active" : "") + "\"><div class=\"name\">" +
      escapeHtml(f.serial || f.file) + "</div><div class=\"meta\">" +
      escapeHtml((f.date || "") + "  ·  " + (f.frames || 0) + " 프레임" + (f.type && f.type.indexOf("RS41") !== 0 ? "  ·  " + f.type : "")) +
      "</div></button></li>").join("");
    ul.querySelectorAll("button").forEach(b => {
      b.onclick = () => { state.current = b.getAttribute("data-file"); loadFlight(state.current); };
    });
  }

  async function getJson(url) {
    const r = await fetch(url, { cache: "no-store" });
    if (r.status === 401) { location.reload(); throw new Error("unauthorized"); }
    if (!r.ok) throw new Error("HTTP " + r.status);
    return r.json();
  }

  function newestCsv() {
    const f = (state.flights || []).find(x => x.file && x.file !== "live");
    return f ? f.file : null;
  }

  // 전체 로딩: 페이지를 열 때, 비행을 바꿀 때, 서버 버퍼가 리셋됐을 때만.
  async function loadFlight(file) {
    const seq = ++state.loadSeq;
    state.busy = true;
    try {
      const q = "?lite=1" + (file ? "&file=" + encodeURIComponent(file) : "");
      const data = await getJson("/api/flight" + q);
      if (seq !== state.loadSeq || !data || data.ok === false) return;
      const pts = data.points || (data.points = []);
      for (let i = 0; i < pts.length; i++) tOf(pts[i]);
      if (data.file) state.current = data.file;
      const live = data.source === "udp";
      state.sync = {
        file: data.file || file,
        epoch: data.epoch != null ? data.epoch : null,
        total: data.total != null ? data.total : pts.length,
        // 라이브와, 아직 쌓이고 있는 가장 최근 CSV 만 증분으로 이어 받는다. 지난 CSV 는 고정.
        poll: live || (data.file && data.file === newestCsv())
      };
      render(data);
      renderFlights(state.flights);
    } catch (e) {
      // 다음 주기에 다시 시도
    } finally {
      if (seq === state.loadSeq) state.busy = false;
    }
  }

  // 증분: 지난번 total 이후 프레임만 받아 붙인다. 요청이 진행 중이면 새로 시작하지 않는다.
  async function pollFlight() {
    const sy = state.sync;
    if (state.busy || !sy.poll || !state.data || document.hidden) return;
    // SSE 가 1 초마다 깨워도 휴대폰이 매초 전체 그래프를 다시 그리지 않게 2 초 간격으로 묶는다.
    const now = Date.now();
    if (now - (state.lastPoll || 0) < 2000) return;
    state.lastPoll = now;
    const seq = state.loadSeq;
    state.busy = true;
    let reload = false;
    try {
      reload = await pollOnce(sy, seq);
    } catch (e) {
      if (String(e && e.message).indexOf("HTTP 404") === 0) reload = true;
    } finally {
      if (seq === state.loadSeq) state.busy = false;
    }
    if (reload && seq === state.loadSeq) loadFlight(sy.file === "live" ? "live" : sy.file);
  }

  // true 를 돌려주면 전체 재로딩이 필요하다 (서버 재시작, 존데 변경, 버퍼 리셋).
  async function pollOnce(sy, seq) {
    const url = "/api/flight?lite=1&file=" + encodeURIComponent(sy.file) + "&since=" + sy.total +
      (sy.epoch != null ? "&epoch=" + sy.epoch : "");
    const d = await getJson(url);
    if (seq !== state.loadSeq || !d || d.ok === false) return false;
    if (d.reset || (sy.epoch != null && d.epoch !== sy.epoch) || d.total < sy.total ||
        (d.status && state.data.status && d.status.serial && state.data.status.serial &&
         d.status.serial !== state.data.status.serial)) {
      return true;
    }
    const add = d.points || [];
    const pts = state.data.points;
    for (let i = 0; i < add.length; i++) { tOf(add[i]); pts.push(add[i]); }
    sy.total = d.total;
    if (d.status) state.data.status = d.status;
    if (d.xdata) state.data.xdata = d.xdata;
    if (add.length) render(state.data);
    return false;
  }

  async function refreshList() {
    const data = await getJson("/api/flights");
    renderFlights(data.flights || []);
    refreshEdt().catch(() => {});
    return data;
  }

  // T-15: 자동 감지된 비행의 EDT 파일 목록 (인증 프록시를 거친 같은 출처 /api/download 로 받는다)
  async function refreshEdt() {
    const ul = $("#edts");
    if (!ul) return;
    const d = await getJson("/api/edt");
    const list = d.edt || [];
    if (!list.length) {
      ul.innerHTML = '<li class="empty">아직 감지된 비행이 없습니다 (GPS 고도가 연속으로 오르면 자동으로 만듭니다).</li>';
      return;
    }
    ul.innerHTML = list.map(e => {
      const st = e.status === "complete" ? "완료" : e.status === "lost" ? "신호 끊김" : "기록 중";
      const h = e.max_height_m != null ? " · 최고 " + Math.round(e.max_height_m) + " m" : "";
      return '<li><a class="edt-item" href="/api/download?file=' + encodeURIComponent(e.file) + '" download="' +
        escapeHtml(e.file) + '"><div class="name">' + escapeHtml(e.serial || e.file) +
        (e.type ? ' <span class="edt-type">' + escapeHtml(e.type) + '</span>' : "") +
         ' <span class="edt-st ' + (e.status === "in_progress" ? "run" : "done") + '">' + st + '</span></div>' +
        '<div class="meta">' + escapeHtml((e.launch || "") + " UTC 발사" + h + " · " + (e.records != null ? e.records : "?") + " 행") +
        '</div><div class="meta">' + escapeHtml(e.file) + ' ⬇</div></a></li>';
    }).join("");
  }

  async function boot() {
    bindTabs();
    if (window.RS41View) bindViewToggle();
    setTab(readStoredTab(), false);
    const params = new URLSearchParams(window.location.search);
    const staticMode = params.get("static") === "1";
    if (params.get("file")) state.current = params.get("file");
    let list = { flights: [] };
    try { list = await refreshList(); } catch (e) {}
    if (!state.current && list.flights && list.flights.length) {
      state.current = list.flights[0].file;
    }
    await loadFlight(state.current);
    if (staticMode) return;
    if (window.EventSource) {
      try {
        const es = new EventSource("/api/stream");
        es.onmessage = ev => {
          try {
            const msg = JSON.parse(ev.data);
            if (msg.status) {
              // If live frames belong to current/latest flight, reload points occasionally
            }
            if (msg.refresh) pollFlight();
          } catch (e) {}
        };
      } catch (e) {}
    }
    setInterval(pollFlight, 4000);
    setInterval(() => { refreshList().catch(() => {}); }, 15000);
    document.addEventListener("visibilitychange", () => { if (!document.hidden) pollFlight(); });
  }

  document.querySelectorAll('input[name="xdata-axis"]').forEach(r => {
    r.addEventListener("change", () => {
      if (!r.checked) return;
      state.xdataAxis = r.value;
      if (state.data) drawXdataCharts(state.data);
    });
  });
  const ov = $("#xdata-overlay");
  if (ov) ov.addEventListener("change", () => {
    state.xdataOverlay = ov.checked;
    if (state.data) drawXdataCharts(state.data);
  });

  window.addEventListener("resize", () => { if (state.data) render(state.data); });
  boot();
})();
