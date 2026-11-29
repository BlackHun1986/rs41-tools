// 스펙트럼 스캐너 UI (400–406 MHz). 서버는 /api/spectrum 에서 마지막 스캔 결과를 주고,
// POST /api/spectrum/scan 으로 스캔을, POST /api/tune 으로 수신 주파수 변경을 요청한다.
// 스캔 중에는 수신 데몬이 수신을 잠시 멈췄다가 같은 주파수로 재개한다 (Airspy 는 한 프로세스만 열 수 있음).
(function () {
  const F_LO = 400.0, F_HI = 406.0;
  const HDR = { "X-Requested-With": "rs41" };
  const $ = (s) => document.querySelector(s);
  const params = new URLSearchParams(window.location.search);
  const staticMode = params.get("static") === "1";
  const S = { result: null, since: 0, rx: null, history: [], busy: false, live: false, liveStart: 0, nextAt: 0, enabled: true, msg: "", msgCls: "", yMax: 30, tightSince: 0 };
  const MAX_HIST = 60, LIVE_MAX_MS = 10 * 60 * 1000, LIVE_GAP_MS = 3000;

  const esc = (s) => String(s == null ? "" : s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));

  function setStatus(text, cls) {
    const e = $("#scan-status");
    if (!e) return;
    e.textContent = text;
    e.className = "scan-status" + (cls ? " " + cls : "");
  }

  function specAbove(r) {
    const fl = r.floor_dbfs;
    return r.db.map((v) => v - fl);
  }
  const freqOf = (r, i) => r.f_start_mhz + (i * r.step_khz) / 1000;

  function drawSpectrum() {
    const cv = $("#c-spec");
    if (!cv) return;
    const ctx = cv.getContext("2d");
    const dpr = window.devicePixelRatio || 1;
    const w = cv.clientWidth, h = cv.clientHeight;
    cv.width = Math.max(1, Math.floor(w * dpr));
    cv.height = Math.max(1, Math.floor(h * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#fff";
    ctx.fillRect(0, 0, w, h);
    const pad = { l: 48, r: 12, t: 14, b: 30 };
    const iw = w - pad.l - pad.r, ih = h - pad.t - pad.b;
    const r = S.result;
    let ymax = S.yMax || 30;
    let above = null;
    if (r && r.db && r.db.length) {
      above = specAbove(r);
      const dataMax = Math.max.apply(null, above);
      const need = Math.max(30, Math.ceil((dataMax * 1.15) / 10) * 10);
      const now = Date.now();
      if (need > ymax) {
        ymax = need;
        S.tightSince = 0;
      } else if (dataMax < 0.3 * ymax && ymax > 30) {
        if (!S.tightSince) S.tightSince = now;
        else if (now - S.tightSince >= 60000) {
          ymax = need;
          S.tightSince = 0;
        }
      } else {
        S.tightSince = 0;
      }
      S.yMax = ymax;
    }
    const ymin = -5;
    const sx = (f) => pad.l + ((f - F_LO) / (F_HI - F_LO)) * iw;
    const sy = (v) => pad.t + ih - ((v - ymin) / (ymax - ymin)) * ih;
    ctx.font = "11px sans-serif";
    ctx.strokeStyle = "#eee";
    ctx.fillStyle = "#667";
    ctx.lineWidth = 1;
    const ystep = ymax > 60 ? 20 : 10;
    for (let v = 0; v <= ymax; v += ystep) {
      const y = sy(v);
      ctx.beginPath(); ctx.moveTo(pad.l, y); ctx.lineTo(pad.l + iw, y); ctx.stroke();
      ctx.textAlign = "right"; ctx.textBaseline = "middle";
      ctx.fillText(v + " dB", pad.l - 6, y);
    }
    for (let f = F_LO; f <= F_HI + 1e-9; f += 0.5) {
      const x = sx(f);
      ctx.strokeStyle = Math.abs(f - Math.round(f)) < 1e-9 ? "#e2e2e2" : "#f2f2f2";
      ctx.beginPath(); ctx.moveTo(x, pad.t); ctx.lineTo(x, pad.t + ih); ctx.stroke();
      if (Math.abs(f - Math.round(f)) < 1e-9) {
        ctx.fillStyle = "#667"; ctx.textAlign = "center"; ctx.textBaseline = "top";
        ctx.fillText(f.toFixed(0), x, pad.t + ih + 6);
      }
    }
    ctx.textAlign = "right"; ctx.textBaseline = "top"; ctx.fillStyle = "#667";
    ctx.fillText("MHz", pad.l + iw, pad.t + ih + 16);
    ctx.strokeStyle = "#444";
    ctx.strokeRect(pad.l, pad.t, iw, ih);

    // 현재 수신 주파수
    const rxf = S.rx && Number.isFinite(S.rx.freq_mhz) ? S.rx.freq_mhz : (r && r.rx_freq_mhz);
    if (rxf && rxf >= F_LO && rxf <= F_HI) {
      ctx.save();
      ctx.setLineDash([5, 4]);
      ctx.strokeStyle = "#d35400";
      ctx.beginPath(); ctx.moveTo(sx(rxf), pad.t); ctx.lineTo(sx(rxf), pad.t + ih); ctx.stroke();
      ctx.restore();
      ctx.fillStyle = "#d35400"; ctx.textAlign = "left"; ctx.textBaseline = "top";
      const lbl = "수신 " + rxf.toFixed(3);
      const tx = sx(rxf) + 4 + 80 > pad.l + iw ? sx(rxf) - 84 : sx(rxf) + 4;
      ctx.fillText(lbl, tx, pad.t + 2);
    }
    if (!above) {
      ctx.fillStyle = "#5c6b7a"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
      ctx.font = "13px sans-serif";
      ctx.fillText("스캔 결과 없음", pad.l + iw / 2, pad.t + ih / 2);
      return;
    }
    // 스펙트럼 (바닥 위 dB)
    ctx.beginPath();
    above.forEach((v, i) => {
      const x = sx(freqOf(r, i)), y = sy(Math.max(ymin, Math.min(ymax, v)));
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.strokeStyle = "#1f4e8c"; ctx.lineWidth = 1.2; ctx.stroke();
    ctx.lineTo(sx(freqOf(r, above.length - 1)), sy(ymin));
    ctx.lineTo(sx(freqOf(r, 0)), sy(ymin));
    ctx.closePath();
    ctx.fillStyle = "rgba(31,78,140,.12)"; ctx.fill();
    // 피크 표시
    (r.peaks || []).forEach((p) => {
      const x = sx(p.freq_mhz), y = sy(Math.min(ymax, p.above_db));
      ctx.fillStyle = "#c0392b";
      ctx.beginPath(); ctx.arc(x, y, 3, 0, 2 * Math.PI); ctx.fill();
      ctx.fillStyle = "#222"; ctx.textAlign = "center"; ctx.textBaseline = "bottom"; ctx.font = "11px sans-serif";
      ctx.fillText(p.freq_mhz.toFixed(3), Math.max(pad.l + 24, Math.min(pad.l + iw - 24, x)), Math.max(pad.t + 12, y - 4));
    });
  }

  function color(v) {  // 0..1 → 어두운 파랑 → 청록 → 노랑 → 빨강
    const stops = [[11, 18, 32], [24, 70, 160], [30, 180, 190], [250, 220, 60], [220, 40, 30]];
    const t = Math.max(0, Math.min(1, v)) * (stops.length - 1);
    const i = Math.min(stops.length - 2, Math.floor(t)), f = t - i;
    const c = stops[i].map((a, k) => Math.round(a + (stops[i + 1][k] - a) * f));
    return "rgb(" + c.join(",") + ")";
  }

  function drawWaterfall() {
    const cv = $("#c-wf");
    if (!cv) return;
    const ctx = cv.getContext("2d");
    const dpr = window.devicePixelRatio || 1;
    const w = cv.clientWidth, h = cv.clientHeight;
    cv.width = Math.max(1, Math.floor(w * dpr));
    cv.height = Math.max(1, Math.floor(h * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#0b1220";
    ctx.fillRect(0, 0, w, h);
    const pad = { l: 48, r: 12 };
    const iw = w - pad.l - pad.r;
    const rowH = Math.max(2, Math.min(6, Math.floor(h / MAX_HIST)));
    const rows = S.history.slice(-Math.floor(h / rowH));
    rows.slice().reverse().forEach((rec, ri) => {  // 최신이 맨 위
      const n = rec.above.length;
      const y = ri * rowH;
      const cols = Math.floor(iw);
      for (let x = 0; x < cols; x++) {
        // 열 하나가 덮는 bin 들의 최대값 (좁은 신호가 사라지지 않게)
        const i0 = Math.floor((x / cols) * n), i1 = Math.max(i0 + 1, Math.floor(((x + 1) / cols) * n));
        let m = -99;
        for (let i = i0; i < i1 && i < n; i++) if (rec.above[i] > m) m = rec.above[i];
        ctx.fillStyle = color((m - 2) / 40);
        ctx.fillRect(pad.l + x, y, 1, rowH);
      }
    });
    ctx.fillStyle = "#9fb0c6"; ctx.font = "11px sans-serif"; ctx.textAlign = "right"; ctx.textBaseline = "bottom";
    ctx.fillText("워터폴 (위=최신)", pad.l + iw - 4, h - 4);
  }

  function renderPeaks() {
    const tb = $("#scan-peaks");
    const r = S.result;
    if (!r || !r.peaks || !r.peaks.length) {
      tb.innerHTML = '<tr><td colspan="5" class="empty">' + (r ? "검출된 신호가 없습니다 (바닥 위 " + "8 dB 이상 없음)." : "스캔 결과가 없습니다.") + "</td></tr>";
      return;
    }
    const rxf = S.rx && Number.isFinite(S.rx.freq_mhz) ? S.rx.freq_mhz : r.rx_freq_mhz;
    const rows = r.peaks.slice().sort((a, b) => b.above_db - a.above_db);
    tb.innerHTML = rows.map((p) => {
      const cur = rxf && Math.abs(p.freq_mhz - rxf) < 0.006;
      return '<tr class="' + (cur ? "rx" : "") + '"><td class="num"><b>' + p.freq_mhz.toFixed(3) + "</b>" +
        (cur ? '<span class="tag">수신 중</span>' : "") + '</td><td class="num">+' + p.above_db.toFixed(1) + ' dB</td><td class="num">' +
        p.dbfs.toFixed(1) + '</td><td class="num">' + p.bw_khz.toFixed(1) + ' kHz</td><td>' +
        (cur ? "" : '<button class="btn tune-btn" type="button" data-f="' + p.freq_mhz.toFixed(3) + '">이 주파수로 수신</button>') +
        "</td></tr>";
    }).join("");
    tb.querySelectorAll(".tune-btn").forEach((b) => { b.onclick = () => tune(b.getAttribute("data-f")); });
  }

  function renderWarn() {
    const w = $("#scan-warn");
    const r = S.result;
    const list = r && r.warnings ? r.warnings.slice() : [];
    if (r && r.peaks && r.peaks.some((p) => p.above_db > 70) && !list.length)
      list.push("신호가 잡음 바닥보다 70 dB 이상 강합니다. 수신 이득이 높으면 과부하(가짜 신호)가 생길 수 있으니 스캔 이득을 낮춰 다시 확인하세요.");
    if (list.length) { w.hidden = false; w.innerHTML = list.map(esc).join("<br>"); } else { w.hidden = true; w.textContent = ""; }
  }

  function describeResult() {
    const r = S.result;
    if (!r) return;
    const n = (r.peaks || []).length;
    setStatus("마지막 스캔 " + r.time + " · 이득 " + r.gain + " · 잡음 바닥 " + r.floor_dbfs.toFixed(1) + " dBFS · 신호 " + n + "개" +
      (r.clip_pct > 0 ? " · 포화 " + r.clip_pct + "%" : ""), S.msgCls);
  }

  function renderAll() {
    drawSpectrum(); drawWaterfall(); renderPeaks(); renderWarn();
  }

  function setBusy(b) {
    S.busy = b;
    const btn = $("#scan-once");
    if (btn) { btn.disabled = b; btn.textContent = b ? "스캔 중…" : "1회 스캔"; }
  }

  function onResult(r) {
    S.result = r;
    S.since = r.epoch || S.since;
    S.history.push({ above: specAbove(r), epoch: r.epoch });
    if (S.history.length > MAX_HIST) S.history.shift();
    renderAll();
  }

  async function poll() {
    let d;
    try {
      const resp = await fetch("/api/spectrum?since=" + S.since, { cache: "no-store" });
      d = await resp.json();
    } catch (e) { return; }
    if (!d.enabled) {
      S.enabled = false;
      setStatus("스캐너를 쓸 수 없습니다: 서버에 제어 디렉터리가 설정되지 않았습니다.", "err");
      const b = $("#scan-once"); if (b) b.disabled = true;
      return;
    }
    S.rx = d.rx;
    const st = d.status;
    const wasBusy = S.busy;
    if (d.result) onResult(d.result);
    else if (d.rx) { drawSpectrum(); renderPeaks(); }
    if (d.stale) {
      setBusy(false); S.live = false; const lv = $("#scan-live"); if (lv) lv.checked = false;
      setStatus("수신기 서비스가 응답하지 않습니다. rs41-receiver 가 실행 중인지 확인하세요 (systemctl status rs41-receiver).", "err");
      return;
    }
    if (d.pending) { setBusy(true); setStatus("수신기가 요청을 가져가길 기다리는 중…", "busy"); return; }
    if (st && st.state === "running") { setBusy(true); setStatus("스캔 중… 수신이 잠시 멈춥니다 (몇 초).", "busy"); return; }
    setBusy(false);
    if (st && st.state === "error" && wasBusy) {
      setStatus("스캔 실패: " + (st.msg || "알 수 없는 오류"), "err");
      S.live = false; const lv = $("#scan-live"); if (lv) lv.checked = false;
      return;
    }
    if (wasBusy && S.live) S.nextAt = Date.now() + LIVE_GAP_MS;
    if (S.result && !(S.msg)) describeResult();
    if (st && st.state === "error" && !S.result) setStatus("스캔 실패: " + (st.msg || ""), "err");
  }

  async function startScan() {
    if (!S.enabled || S.busy) return;
    const g = parseInt($("#scan-gain").value, 10);
    const q = Number.isFinite(g) ? "?gain=" + g : "";
    setBusy(true);
    setStatus("스캔을 요청했습니다…", "busy");
    S.msg = "";
    try {
      const r = await fetch("/api/spectrum/scan" + q, { method: "POST", headers: HDR });
      const d = await r.json();
      if (!d.ok) { setBusy(false); setStatus("스캔 요청 실패: " + (d.msg || r.status), "err"); S.live = false; $("#scan-live").checked = false; }
    } catch (e) { setBusy(false); setStatus("스캔 요청 실패: 서버에 연결할 수 없습니다.", "err"); }
  }

  async function tune(f) {
    const rxf = f;
    if (!window.confirm("수신 주파수를 " + rxf + " MHz 로 바꾸고 설정 파일(freq=)에 저장한 뒤 수신기를 다시 시작합니다. 계속할까요?")) return;
    S.live = false; const lv = $("#scan-live"); if (lv) lv.checked = false;
    setStatus("주파수를 " + rxf + " MHz 로 바꾸는 중…", "busy");
    try {
      const r = await fetch("/api/tune?freq=" + encodeURIComponent(rxf), { method: "POST", headers: HDR });
      const d = await r.json();
      if (d.ok) {
        S.msg = "tune";
        setStatus("수신 주파수를 " + d.freq_mhz.toFixed(3) + " MHz 로 변경했습니다. " + (d.persisted ? "(설정 파일에 저장됨)" : "(설정 파일에는 저장되지 않음: " + (d.msg || "") + ")"),
          d.persisted ? "" : "err");
        setTimeout(() => { S.msg = ""; }, 8000);
        S.rx = { freq_mhz: d.freq_mhz, state: "rx" };
        renderAll();
      } else {
        setStatus("주파수 변경 실패: " + (d.msg || r.status), "err");
      }
    } catch (e) { setStatus("주파수 변경 실패: 서버에 연결할 수 없습니다.", "err"); }
  }

  function liveTick() {
    if (!S.live || S.busy || !S.enabled) return;
    if (Date.now() - S.liveStart > LIVE_MAX_MS) {
      S.live = false; $("#scan-live").checked = false;
      setStatus("연속 스캔을 10분 후 자동으로 껐습니다.", "");
      return;
    }
    if (Date.now() >= S.nextAt) startScan();
  }

  function bindHover() {
    const cv = $("#c-spec"), hv = $("#spec-hover");
    if (!cv) return;
    cv.addEventListener("mousemove", (ev) => {
      const r = S.result;
      if (!r) { hv.textContent = ""; return; }
      const rect = cv.getBoundingClientRect();
      const pad = { l: 48, r: 12 };
      const x = ev.clientX - rect.left;
      const f = F_LO + ((x - pad.l) / (rect.width - pad.l - pad.r)) * (F_HI - F_LO);
      if (f < F_LO || f > F_HI) { hv.textContent = ""; return; }
      const i = Math.round(((f - r.f_start_mhz) * 1000) / r.step_khz);
      const v = r.db[Math.max(0, Math.min(r.db.length - 1, i))];
      hv.textContent = f.toFixed(3) + " MHz · +" + (v - r.floor_dbfs).toFixed(1) + " dB";
    });
    cv.addEventListener("mouseleave", () => { hv.textContent = ""; });
  }

  function init() {
    if (!$("#scanner")) return;
    $("#scan-once").onclick = startScan;
    $("#scan-live").onchange = (e) => {
      S.live = e.target.checked;
      if (S.live) { S.liveStart = Date.now(); S.nextAt = 0; liveTick(); }
    };
    bindHover();
    renderAll();
    poll();
    if (staticMode) return;
    setInterval(poll, 800);
    setInterval(liveTick, 500);
    window.addEventListener("resize", renderAll);
  }
  init();
})();
