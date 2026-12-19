const MAX_LOCAL = 120;
let historyData = [];
let alertsCache = [];
let windowSize = 60;
let activeFilter = "ALL";
let searchQuery = "";

const dotClassMap = {
  NORMAL: "online",
  WARNING: "warn",
  ANOMALY: "coral",
  SENSOR_ERROR: "warn",
};

function makeSparkline(id, color) {
  const ctx = document.getElementById(id).getContext("2d");
  return new Chart(ctx, {
    type: "line",
    data: {
      labels: [],
      datasets: [{
        data: [],
        borderColor: color,
        borderWidth: 1.8,
        tension: 0.35,
        pointRadius: 0,
        fill: false,
      }],
    },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      animation: false,
      plugins: { legend: { display: false }, tooltip: { enabled: false } },
      scales: {
        x: { display: false },
        y: { display: false },
      },
    },
  });
}

function makeLineChart(id, datasets, yTitle) {
  const ctx = document.getElementById(id).getContext("2d");
  return new Chart(ctx, {
    type: "line",
    data: { labels: [], datasets },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      animation: false,
      interaction: { mode: "index", intersect: false },
      plugins: {
        legend: {
          labels: { color: "#c4c9be", boxWidth: 10, font: { size: 10.5 } },
        },
      },
      scales: {
        x: {
          ticks: { color: "#7c8277", maxTicksLimit: 9, font: { size: 10 } },
          grid: { color: "rgba(255, 255, 255, 0.04)" },
        },
        y: {
          title: { display: Boolean(yTitle), text: yTitle, color: "#7c8277", font: { size: 10 } },
          ticks: { color: "#7c8277", font: { size: 10 } },
          grid: { color: "rgba(255, 255, 255, 0.06)" },
        },
      },
    },
  });
}

const sparkRms = makeSparkline("spark-rms", "#d2f85a");
const sparkCrest = makeSparkline("spark-crest", "#d2f85a");
const sparkAi = makeSparkline("spark-ai", "#f0655d");
const sparkBw = makeSparkline("spark-bw", "#4ade80");

const accelChart = makeLineChart("chart-accel", [
  { label: "X (g)", data: [], borderColor: "#d2f85a", borderWidth: 1.6, tension: 0.25, pointRadius: 0 },
  { label: "Y (g)", data: [], borderColor: "#60a5fa", borderWidth: 1.6, tension: 0.25, pointRadius: 0 },
  { label: "Z (g)", data: [], borderColor: "#4ade80", borderWidth: 1.6, tension: 0.25, pointRadius: 0 },
], "g");

const envChart = makeLineChart("chart-env", [
  { label: "Temp (°C)", data: [], borderColor: "#f0655d", borderWidth: 1.8, tension: 0.25, pointRadius: 0 },
  { label: "Humidity (%)", data: [], borderColor: "#60a5fa", borderWidth: 1.8, tension: 0.25, pointRadius: 0 },
], "");

const aiChart = makeLineChart("chart-ai", [
  {
    label: "Anomaly Score (MOCK AI: higher = worse)",
    data: [],
    borderColor: "#d2f85a",
    backgroundColor: "rgba(210, 248, 90, 0.09)",
    fill: true,
    borderWidth: 2,
    tension: 0.25,
    pointRadius: 2,
    pointBackgroundColor: "#d2f85a",
  },
  {
    label: "Warning (0.45)",
    data: [],
    borderColor: "#eab308",
    borderDash: [5, 4],
    borderWidth: 1.3,
    pointRadius: 0,
  },
  {
    label: "Anomaly (0.70)",
    data: [],
    borderColor: "#f0655d",
    borderDash: [5, 4],
    borderWidth: 1.3,
    pointRadius: 0,
  },
], "score");

const intervalChart = makeLineChart("chart-interval", [
  {
    label: "Reporting Interval (ms)",
    data: [],
    borderColor: "#4ade80",
    backgroundColor: "rgba(74, 222, 128, 0.08)",
    fill: true,
    borderWidth: 1.8,
    stepped: true,
    pointRadius: 0,
  },
], "ms");

function shortTime(iso) {
  if (!iso) return "--";
  return new Date(iso).toLocaleTimeString();
}

function updateSpark(chart, values) {
  chart.data.labels = values.map((_, i) => i);
  chart.data.datasets[0].data = values;
  chart.update();
}

function renderCharts() {
  const slice = historyData.slice(-windowSize);
  const sparkSlice = historyData.slice(-24);
  const labels = slice.map((r) => shortTime(r.received_at));

  updateSpark(sparkRms, sparkSlice.map((r) => r.sensors.features.rms_g));
  updateSpark(sparkCrest, sparkSlice.map((r) => r.sensors.features.crest_factor));
  updateSpark(sparkAi, sparkSlice.map((r) => r.anomaly_score));
  updateSpark(sparkBw, sparkSlice.map((r) => {
    const intMs = r.adaptive.report_interval_ms;
    return Math.max(0, Math.round((1 - 200 / Math.max(200, intMs)) * 100));
  }));

  accelChart.data.labels = labels;
  accelChart.data.datasets[0].data = slice.map((r) => r.sensors.accel_x_g);
  accelChart.data.datasets[1].data = slice.map((r) => r.sensors.accel_y_g);
  accelChart.data.datasets[2].data = slice.map((r) => r.sensors.accel_z_g);
  accelChart.update();

  envChart.data.labels = labels;
  envChart.data.datasets[0].data = slice.map((r) => r.sensors.temp_ambient_c);
  envChart.data.datasets[1].data = slice.map((r) => r.sensors.humidity_pct);
  envChart.update();

  const aiInner = document.getElementById("ai-chart-inner");
  if (aiInner) {
    aiInner.style.width = `${Math.max(680, slice.length * 18)}px`;
  }
  aiChart.data.labels = labels;
  aiChart.data.datasets[0].data = slice.map((r) => r.anomaly_score);
  aiChart.data.datasets[1].data = slice.map((r) => r.threshold_warning);
  aiChart.data.datasets[2].data = slice.map((r) => r.threshold_anomaly);
  aiChart.update();

  intervalChart.data.labels = labels;
  intervalChart.data.datasets[0].data = slice.map((r) => r.adaptive.report_interval_ms);
  intervalChart.update();
}

function renderAlertsTable() {
  const tbody = document.getElementById("alerts-body");
  const filtered = alertsCache.filter((a) => {
    const matchTab = activeFilter === "ALL" || a.condition === activeFilter;
    const hay = `${a.condition} ${a.severity} ${a.ai_engine} ${a.data_source}`.toLowerCase();
    const matchSearch = !searchQuery || hay.includes(searchQuery);
    return matchTab && matchSearch;
  });

  if (filtered.length === 0) {
    tbody.innerHTML = '<tr><td colspan="6" class="muted center" style="padding:20px;">No matching events.</td></tr>';
    return;
  }

  tbody.innerHTML = filtered.slice(0, 60).map((a) => {
    const dot = dotClassMap[a.condition] || "muted";
    const temp = a.temp_ambient_c !== null && a.temp_ambient_c !== undefined ? `${a.temp_ambient_c.toFixed(1)} °C` : "ERR";
    const score = a.anomaly_score !== null && a.anomaly_score !== undefined ? a.anomaly_score.toFixed(2) : "N/A";
    return `
      <tr>
        <td>
          <span class="cell-primary">${a.ai_engine}</span>
          <span class="cell-sub">${shortTime(a.timestamp)} · ${a.data_source}</span>
        </td>
        <td>${a.severity}</td>
        <td>
          <span class="cell-primary">${a.rms_g.toFixed(3)} g</span>
          <span class="cell-sub">Peak ${a.peak_g.toFixed(3)} g</span>
        </td>
        <td>${temp}</td>
        <td>${score}</td>
        <td><span class="state-inline ${a.condition}"><span class="status-dot ${dot}"></span>${a.condition}</span></td>
      </tr>
    `;
  }).join("");

  // Right-panel recent alerts queue (top 4)
  const queue = document.getElementById("queue-list");
  queue.innerHTML = alertsCache.slice(0, 4).map((a, idx) => `
    <div class="queue-item">
      <span class="queue-idx">${idx + 1}</span>
      <div class="queue-meta">
        <div class="queue-name">${a.condition}</div>
        <div class="queue-sub">${shortTime(a.timestamp)} · RMS ${a.rms_g.toFixed(2)}g</div>
      </div>
      <span class="state-inline ${a.condition}" style="font-size:10.5px;">${a.severity}</span>
    </div>
  `).join("") || '<div class="muted" style="font-size:11.5px;">No anomalies or warnings yet.</div>';
}

function setBar(id, txtId, ok, label) {
  const bar = document.getElementById(id);
  const txt = document.getElementById(txtId);
  bar.style.width = ok ? "100%" : "0%";
  bar.className = "bar-fill " + (ok ? "green" : "muted");
  txt.textContent = label;
}

function renderSnapshot(snapshot) {
  if (!snapshot) return;
  const { latest, stats } = snapshot;

  document.getElementById("stat-pkts").textContent = stats.total_packets;
  document.getElementById("stat-fixed-pkts").textContent = stats.fixed_baseline_packets;
  document.getElementById("stat-bytes").textContent = `${stats.total_bytes.toLocaleString()} B`;
  document.getElementById("stat-bw").textContent = `${stats.bandwidth_reduction_pct}%`;
  document.getElementById("kpi-pkt-sub").textContent = `${stats.total_packets} adaptive / ${stats.fixed_baseline_packets} fixed`;
  document.getElementById("nav-pkt-count").textContent = stats.total_packets;
  document.getElementById("nav-anom-count").textContent = stats.total_anomalies;
  document.getElementById("hlth-recon").textContent = stats.reconnections;
  document.getElementById("code-loss").textContent = `${stats.packet_loss} / ${stats.invalid_packets}`;

  document.getElementById("bar-bw").style.width = `${Math.min(100, stats.bandwidth_reduction_pct)}%`;
  document.getElementById("bar-bw-txt").textContent = `${stats.bandwidth_reduction_pct}%`;

  if (!latest) return;

  document.getElementById("kpi-rms").textContent = `${latest.sensors.features.rms_g.toFixed(3)} g`;
  document.getElementById("kpi-peak-sub").textContent = `Peak: ${latest.sensors.features.peak_g.toFixed(3)} g`;
  document.getElementById("kpi-crest").textContent = latest.sensors.features.crest_factor.toFixed(2);
  const tempTxt = latest.sensors.temp_ambient_c !== null ? `${latest.sensors.temp_ambient_c.toFixed(1)} °C` : "ERR";
  const humTxt = latest.sensors.humidity_pct !== null ? `${latest.sensors.humidity_pct.toFixed(1)} %` : "ERR";
  document.getElementById("kpi-env-sub").textContent = `Ambient: ${tempTxt} / ${humTxt}`;

  document.getElementById("kpi-ai-status").textContent =
    latest.anomaly_score === null ? "BYPASSED" : latest.anomaly_score.toFixed(2);
  document.getElementById("kpi-ai-sub").textContent =
    `Threshold: ${latest.threshold_anomaly.toFixed(2)} (${latest.ai_engine})`;

  document.getElementById("last-update").textContent =
    `Updated ${shortTime(latest.received_at)} · Uptime ${(latest.timestamp_ms / 1000).toFixed(1)}s`;
  document.getElementById("ai-learning").textContent = latest.learning_status;
  document.getElementById("adp-fs").textContent = `${latest.adaptive.sampling_rate_hz} Hz`;
  document.getElementById("adp-interval").textContent = `${latest.adaptive.report_interval_ms} ms`;
  document.getElementById("kv-fs").textContent = `${latest.adaptive.sampling_rate_hz} Hz`;
  document.getElementById("kv-int").textContent = `${latest.adaptive.report_interval_ms} ms`;

  // Inspector card
  document.getElementById("insp-kicker").textContent = `SEQ #${latest.seq} · ${latest.ai_engine}`;
  const stateEl = document.getElementById("kpi-state");
  stateEl.textContent = latest.machine_state;
  stateEl.style.color =
    latest.machine_state === "NORMAL" ? "var(--green)" :
      latest.machine_state === "ANOMALY" ? "var(--coral)" : "var(--yellow)";
  document.getElementById("insp-desc").textContent =
    latest.sensor_error
      ? "MPU6050 read error detected. AI inference bypassed for this frame."
      : `Condition classified under ${latest.experiment_mode} mode (${latest.data_source}).`;

  document.getElementById("code-sensors").textContent =
    `MPU:${latest.sensors.mpu6050_status} DHT:${latest.sensors.dht11_status}`;
  document.getElementById("code-vib").textContent =
    `${latest.sensors.features.rms_g.toFixed(3)} / ${latest.sensors.features.peak_g.toFixed(3)} g`;
  document.getElementById("code-crest").textContent = latest.sensors.features.crest_factor.toFixed(2);
  document.getElementById("code-ai").textContent =
    latest.anomaly_score === null ? "N/A" : latest.anomaly_score.toFixed(3);

  // Header badges
  const srcBadge = document.getElementById("source-badge");
  srcBadge.textContent = latest.data_source;
  srcBadge.className = "meta-badge " + (latest.data_source === "SIMULATED" ? "mock" : "real");

  const aiBadge = document.getElementById("ai-badge");
  aiBadge.textContent = latest.ai_engine;
  aiBadge.className = "meta-badge " + (latest.ai_engine === "MOCK_AI" ? "mock" : "real");

  document.getElementById("exp-badge").textContent = latest.experiment_mode;

  // Sidebar health bars
  setBar("bar-esp32", "bar-esp32-txt", latest.health.esp32_connected, latest.health.esp32_connected ? "ON" : "OFF");
  setBar("bar-stm32", "bar-stm32-txt", latest.health.stm32_connected, latest.health.stm32_connected ? "ON" : "OFF");
  setBar("bar-esp8266", "bar-esp8266-txt", latest.health.esp8266_wifi_connected, latest.health.esp8266_wifi_connected ? "ON" : "OFF");
}

function connectWS() {
  const proto = location.protocol === "https:" ? "wss" : "ws";
  const ws = new WebSocket(`${proto}://${location.host}/ws`);
  const dot = document.getElementById("ws-dot");
  const label = document.getElementById("conn-label");

  ws.onopen = () => {
    dot.classList.add("online");
    label.textContent = "Live";
  };
  ws.onclose = () => {
    dot.classList.remove("online");
    label.textContent = "Reconnecting";
    setTimeout(connectWS, 2000);
  };
  ws.onmessage = (evt) => {
    const msg = JSON.parse(evt.data);
    if (msg.type === "init") {
      historyData = msg.payload.history.slice(-MAX_LOCAL);
      alertsCache = msg.payload.alerts.slice();
      renderSnapshot(msg.payload.snapshot);
      renderCharts();
      renderAlertsTable();
    } else if (msg.type === "telemetry") {
      const latest = msg.payload.latest;
      if (latest) {
        historyData.push(latest);
        if (historyData.length > MAX_LOCAL) historyData.shift();
        if (["WARNING", "ANOMALY", "SENSOR_ERROR"].includes(latest.machine_state)) {
          alertsCache.unshift({
            timestamp: latest.received_at,
            condition: latest.machine_state,
            severity: latest.severity,
            rms_g: latest.sensors.features.rms_g,
            peak_g: latest.sensors.features.peak_g,
            temp_ambient_c: latest.sensors.temp_ambient_c,
            anomaly_score: latest.anomaly_score,
            ai_engine: latest.ai_engine,
            data_source: latest.data_source,
          });
          if (alertsCache.length > 120) alertsCache.pop();
        }
      }
      renderSnapshot(msg.payload);
      renderCharts();
      renderAlertsTable();
    } else if (msg.type === "reset") {
      historyData = [];
      alertsCache = [];
      renderSnapshot(msg.payload);
      renderCharts();
      renderAlertsTable();
    }
  };
}

document.getElementById("time-range").addEventListener("change", (e) => {
  windowSize = parseInt(e.target.value, 10);
  renderCharts();
});

document.getElementById("filter-input").addEventListener("input", (e) => {
  searchQuery = e.target.value.trim().toLowerCase();
  renderAlertsTable();
});

document.querySelectorAll("#state-tabs .tab-btn").forEach((btn) => {
  btn.addEventListener("click", () => {
    document.querySelectorAll("#state-tabs .tab-btn").forEach((b) => b.classList.remove("active"));
    btn.classList.add("active");
    activeFilter = btn.dataset.filter;
    renderAlertsTable();
  });
});

document.getElementById("btn-reset").addEventListener("click", async () => {
  await fetch("/api/reset", { method: "POST" });
});

connectWS();
