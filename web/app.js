
(function () {
  const $ = (s, r) => (r || document).querySelector(s);
  const state = { flights: [], current: null, data: null };

  function fmt(v, n, u) {
    if (v === null || v === undefined || Number.isNaN(v)) return "—";
    const s = Number(v).toFixed(n);
    return u ? s + " " + u : s;
  }

  function setText(id, t) { const e = document.getElementById(id); if (e) e.textContent = t; }

  function drawChart(canvas, series, opts) {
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
    const pts = series.filter(p => Number.isFinite(p.x) && Number.isFinite(p.y));
    if (!pts.length) {
      ctx.fillStyle = "#5c6b7a";
      ctx.font = "13px sans-serif";
      ctx.fillText("데이터 없음", pad.l, h / 2);
      return;
    }
    let xmin = Math.min(...pts.map(p => p.x)), xmax = Math.max(...pts.map(p => p.x));
    let ymin = Math.min(...pts.map(p => p.y)), ymax = Math.max(...pts.map(p => p.y));
    if (xmin === xmax) { xmin -= 1; xmax += 1; }
    if (ymin === ymax) { ymin -= 1; ymax += 1; }
    const xpad = (xmax - xmin) * 0.05, ypad = (ymax - ymin) * 0.05;
    xmin -= xpad; xmax += xpad; ymin -= ypad; ymax += ypad;
    if (opts && opts.yMin0 && ymin < 0 && Math.min(...pts.map(p => p.y)) >= 0) ymin = 0;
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
      ctx.fillText(yv.toFixed(opts && opts.yInt ? 0 : 1), pad.l - 6, y);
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
    const colors = opts && opts.colors ? opts.colors : ["#1f4e8c"];
    const groups = opts && opts.split ? [pts.filter(p => !p.down), pts.filter(p => p.down)] : [pts];
    groups.forEach((g, gi) => {
      if (!g.length) return;
      ctx.beginPath();
      ctx.strokeStyle = colors[gi] || colors[0];
      ctx.lineWidth = 2;
      g.forEach((p, i) => { if (i === 0) ctx.moveTo(sx(p.x), sy(p.y)); else ctx.lineTo(sx(p.x), sy(p.y)); });
      ctx.stroke();
    });
    ctx.fillStyle = "#333";
    ctx.font = "11px sans-serif";
    ctx.textAlign = "center";
    if (opts && opts.xlabel) ctx.fillText(opts.xlabel, pad.l + iw / 2, h - 8);
  }

  function drawMap(canvas, pts) {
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
      ctx.fillText("위치 데이터 없음", 16, h / 2);
      return;
    }
    const lats = valid.map(p => p.lat), lons = valid.map(p => p.lon);
    let minLa = Math.min(...lats), maxLa = Math.max(...lats);
    let minLo = Math.min(...lons), maxLo = Math.max(...lons);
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
    valid.forEach((p, i) => { if (i === 0) ctx.moveTo(X(p.lon), Y(p.lat)); else ctx.lineTo(X(p.lon), Y(p.lat)); });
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

  function render(data) {
    state.data = data;
    const st = data.status || {};
    setText("v-serial", st.serial || "—");
    setText("v-freq", st.freq_mhz != null ? Number(st.freq_mhz).toFixed(3) + " MHz" : "—");
    setText("v-frame", st.frame != null ? String(st.frame) : "—");
    setText("v-time", st.last_frame || "—");
    setText("v-snr", st.snr != null ? Number(st.snr).toFixed(1) + " dB" : "—");
    setText("v-alt", fmt(st.alt, 1, "m"));
    setText("v-temp", fmt(st.temp, 1, "°C"));
    setText("v-rh", fmt(st.humidity, 1, "%"));
    setText("v-pres", fmt(st.pressure, 1, "hPa"));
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

    const pts = data.points || [];
    const ib = burstIndex(pts);
    const tseries = pts.filter(p => Number.isFinite(p.temp) && Number.isFinite(p.alt))
      .map((p, i) => ({ x: p.temp, y: p.alt, down: pts.indexOf(p) > ib }));
    const hseries = pts.filter(p => Number.isFinite(p.humidity) && Number.isFinite(p.alt))
      .map(p => ({ x: p.humidity, y: p.alt, down: pts.indexOf(p) > ib }));
    const aseries = pts.filter(p => Number.isFinite(p.alt) && Number.isFinite(unixOf(p.timestamp)))
      .map(p => ({ x: unixOf(p.timestamp), y: p.alt, down: pts.indexOf(p) > ib }));
    drawChart($("#c-temp"), tseries, { xlabel: "온도 (°C)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"] });
    drawChart($("#c-hum"), hseries, { xlabel: "상대습도 (%)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"] });
    drawChart($("#c-time"), aseries, { xlabel: "시각 (UTC)", yMin0: true, xTime: true, split: true, colors: ["#1f4e8c", "#d35400"] });
    drawMap($("#c-map"), pts);

    const xd = data.xdata || [];
    const box = $("#xdata");
    if (!xd.length) box.innerHTML = '<div class="empty">이 비행에서 XDATA 가 없습니다.</div>';
    else box.innerHTML = xd.map(b =>
      '<div class="item"><div class="id">' + escapeHtml(b.id) + "  " + escapeHtml(b.name) +
      '</div><div>' + escapeHtml(b.decoded || "") + '</div><div class="hex">' + escapeHtml(b.hex) +
      "</div></div>").join("");

    const tb = $("#frames");
    const recent = pts.slice(-40).reverse();
    tb.innerHTML = recent.map(p =>
      "<tr><td>" + escapeHtml(p.timestamp || "") + "</td><td>" + (p.frame != null ? p.frame : "") +
      "</td><td>" + fmt(p.alt, 1) + "</td><td>" + fmt(p.temp, 1) + "</td><td>" + fmt(p.humidity, 1) +
      "</td><td>" + fmt(p.pressure, 1) + "</td><td>" + escapeHtml(p.xdata_ids || "") + "</td></tr>"
    ).join("");

    const dl = $("#dl");
    if (data.file) {
      dl.href = "/api/download?file=" + encodeURIComponent(data.file);
      dl.style.display = "inline-block";
    }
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
      escapeHtml((f.date || "") + "  ·  " + (f.frames || 0) + " 프레임") +
      "</div></button></li>").join("");
    ul.querySelectorAll("button").forEach(b => {
      b.onclick = () => { state.current = b.getAttribute("data-file"); loadFlight(state.current); };
    });
  }

  async function loadFlight(file) {
    const q = file ? ("?file=" + encodeURIComponent(file)) : "";
    const r = await fetch("/api/flight" + q);
    const data = await r.json();
    if (data.file) state.current = data.file;
    render(data);
    renderFlights(state.flights);
  }

  async function refreshList() {
    const r = await fetch("/api/flights");
    const data = await r.json();
    renderFlights(data.flights || []);
    return data;
  }

  async function boot() {
    const params = new URLSearchParams(window.location.search);
    const staticMode = params.get("static") === "1";
    if (params.get("file")) state.current = params.get("file");
    const list = await refreshList();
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
            if (msg.refresh) loadFlight(state.current);
          } catch (e) {}
        };
      } catch (e) {}
    }
    setInterval(() => { loadFlight(state.current); refreshList(); }, 4000);
  }

  window.addEventListener("resize", () => { if (state.data) render(state.data); });
  boot();
})();
