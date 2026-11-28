
(function () {
  const $ = (s, r) => (r || document).querySelector(s);
  const state = { flights: [], current: null, data: null, xdataAxis: "alt", xdataOverlay: false, xdataSelected: null, _xdataSig: "" };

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
    const overlay = Array.isArray(series) && series.length && series[0] && Array.isArray(series[0].points);
    const groupsIn = overlay
      ? series.map(s => ({
          pts: (s.points || []).filter(p => Number.isFinite(p.x) && Number.isFinite(p.y)),
          color: s.color, label: s.label
        }))
      : [{ pts: series.filter(p => Number.isFinite(p.x) && Number.isFinite(p.y)), color: null, label: "" }];
    const pts = groupsIn.flatMap(g => g.pts);
    if (!pts.length) {
      ctx.fillStyle = "#5c6b7a";
      ctx.font = "13px sans-serif";
      ctx.fillText((opts && opts.emptyText) || "데이터 없음", pad.l, h / 2);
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
    if (overlay) {
      groupsIn.forEach((g) => {
        if (!g.pts.length) return;
        ctx.beginPath();
        ctx.strokeStyle = g.color || colors[0];
        ctx.lineWidth = 2;
        g.pts.forEach((p, i) => { if (i === 0) ctx.moveTo(sx(p.x), sy(p.y)); else ctx.lineTo(sx(p.x), sy(p.y)); });
        ctx.stroke();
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
        ctx.beginPath();
        ctx.strokeStyle = colors[gi] || colors[0];
        ctx.lineWidth = 2;
        g.forEach((p, i) => { if (i === 0) ctx.moveTo(sx(p.x), sy(p.y)); else ctx.lineTo(sx(p.x), sy(p.y)); });
        ctx.stroke();
      });
    }
    ctx.fillStyle = "#333";
    ctx.font = "11px sans-serif";
    ctx.textAlign = "center";
    if (opts && opts.xlabel) ctx.fillText(opts.xlabel, pad.l + iw / 2, h - 8);
  }

  function drawMap(canvas, pts, emptyText) {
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


  function xdataLabel(f) {
    return f.name + (f.unit ? " (" + f.unit + ")" : "");
  }

  function renderXdataSection(data) {
    const fields = data.xdata_fields || [];
    const sig = fields.map(f => f.key).join(",");
    if (state._xdataSig !== sig) {
      state._xdataSig = sig;
      if (state.xdataSelected == null || ![...state.xdataSelected].some(k => fields.some(f => f.key === k))) {
        state.xdataSelected = new Set(fields.map(f => f.key));
      }
      const box = $("#xdata-field-picks");
      if (!fields.length) {
        box.innerHTML = '<span class="empty">변환된 XDATA 필드가 없습니다.</span>';
      } else {
        box.innerHTML = fields.map(f => {
          const on = state.xdataSelected.has(f.key);
          return '<label class="pick"><input type="checkbox" data-key="' + escapeHtml(f.key) + '"' +
            (on ? " checked" : "") + "> " + escapeHtml(xdataLabel(f)) + "</label>";
        }).join("");
        box.querySelectorAll("input").forEach(inp => {
          inp.onchange = () => {
            if (!state.xdataSelected) state.xdataSelected = new Set();
            if (inp.checked) state.xdataSelected.add(inp.getAttribute("data-key"));
            else state.xdataSelected.delete(inp.getAttribute("data-key"));
            if (state.data) drawXdataCharts(state.data);
          };
        });
      }
    }
    drawXdataCharts(data);
  }

  function drawXdataCharts(data) {
    const fields = data.xdata_fields || [];
    const pts = data.points || [];
    const ib = burstIndex(pts);
    const grid = $("#xdata-chart-grid");
    if (!fields.length) {
      grid.innerHTML = '<div class="empty">이 비행에는 변환된 XDATA 값이 없습니다.</div>';
      return;
    }
    const picked = fields.filter(f => !state.xdataSelected || state.xdataSelected.has(f.key));
    if (!picked.length) {
      grid.innerHTML = '<div class="empty">그래프에 표시할 필드를 선택하세요.</div>';
      return;
    }
    const vsTime = state.xdataAxis === "time";
    const colors = ["#1f4e8c", "#c0392b", "#1e8449", "#8e44ad", "#d35400", "#148f77"];
    const seriesFor = (field) => pts
      .filter(p => p.xdata && Number.isFinite(p.xdata[field.key]) &&
        (vsTime ? Number.isFinite(unixOf(p.timestamp)) : Number.isFinite(p.alt)))
      .map((p, i, arr) => {
        const idx = pts.indexOf(p);
        return vsTime
          ? { x: unixOf(p.timestamp), y: p.xdata[field.key], down: idx > ib }
          : { x: p.xdata[field.key], y: p.alt, down: idx > ib };
      });
    if (state.xdataOverlay) {
      grid.className = "xdata-grid overlay";
      grid.innerHTML = '<canvas id="c-xdata-overlay"></canvas>';
      const multi = picked.map((f, i) => ({
        points: seriesFor(f),
        color: colors[i % colors.length],
        label: xdataLabel(f)
      }));
      drawChart($("#c-xdata-overlay"), multi, {
        xlabel: vsTime ? "시각 (UTC)" : "XDATA 변환값",
        yMin0: !vsTime,
        xTime: vsTime,
        overlay: true,
        legend: true
      });
    } else {
      grid.className = "xdata-grid";
      grid.innerHTML = picked.map((f, i) =>
        '<div class="xdata-panel"><h3>' + escapeHtml(xdataLabel(f)) +
        '</h3><canvas id="c-xdata-' + i + '"></canvas></div>').join("");
      picked.forEach((f, i) => {
        drawChart($("#c-xdata-" + i), seriesFor(f), {
          xlabel: vsTime ? "시각 (UTC)" : xdataLabel(f),
          yMin0: !vsTime,
          xTime: vsTime,
          split: true,
          colors: [colors[i % colors.length], "#d35400"]
        });
      });
    }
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

    const pts = data.points || [];
    const ib = burstIndex(pts);
    const tseries = pts.filter(p => Number.isFinite(p.temp) && Number.isFinite(p.alt))
      .map((p, i) => ({ x: p.temp, y: p.alt, down: pts.indexOf(p) > ib }));
    const hseries = pts.filter(p => Number.isFinite(p.humidity) && Number.isFinite(p.alt))
      .map(p => ({ x: p.humidity, y: p.alt, down: pts.indexOf(p) > ib }));
    const aseries = pts.filter(p => Number.isFinite(p.alt) && Number.isFinite(unixOf(p.timestamp)))
      .map(p => ({ x: unixOf(p.timestamp), y: p.alt, down: pts.indexOf(p) > ib }));
    const noAlt = state.nogps ? "GPS 없음 — 고도 데이터 없음" : "데이터 없음";
    drawChart($("#c-temp"), tseries, { xlabel: "온도 (°C)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
    drawChart($("#c-hum"), hseries, { xlabel: "상대습도 (%)", yMin0: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
    drawChart($("#c-time"), aseries, { xlabel: "시각 (UTC)", yMin0: true, xTime: true, split: true, colors: ["#1f4e8c", "#d35400"], emptyText: noAlt });
    drawMap($("#c-map"), pts, state.nogps ? "GPS 없음 — 위치 데이터 없음" : "위치 데이터 없음");
    // GPS/고도와 무관한 시간 추이: 온도 / 습도 / 배터리
    const trend = (key) => pts.filter(p => Number.isFinite(p[key]) && Number.isFinite(unixOf(p.timestamp)))
      .map(p => ({ x: unixOf(p.timestamp), y: p[key] }));
    const tOpts = (label) => ({ xlabel: label, xTime: true, colors: ["#1f4e8c"], emptyText: "아직 값 없음" });
    drawChart($("#c-t-time"), trend("temp"), tOpts("시각 (UTC)"));
    drawChart($("#c-rh-time"), trend("humidity"), tOpts("시각 (UTC)"));
    drawChart($("#c-batt-time"), trend("batt"), tOpts("시각 (UTC)"));
    renderXdataSection(data);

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
      '<tr' + (p.gps_valid === false ? ' class="nogps"' : '') + "><td>" + escapeHtml(p.timestamp || "") + "</td><td>" + (p.frame != null ? p.frame : "") +
      "</td><td>" + (p.gps_valid === false ? "없음" : "정상") +
      "</td><td>" + fmt(p.alt, 1) + "</td><td>" + fmt(p.temp, 1) + "</td><td>" + fmt(p.humidity, 1) +
      "</td><td>" + fmt(p.pressure, 1) + "</td><td>" + fmt(p.batt, 1) + "</td><td>" + escapeHtml(p.xdata_ids || "") + "</td></tr>"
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
