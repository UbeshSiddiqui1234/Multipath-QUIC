const express      = require('express');
const fs           = require('fs');
const path         = require('path');
const cors         = require('cors');
const csv          = require('csv-parser');
const { Readable } = require('stream');

const app     = express();
const PORT    = 5000;
const METRICS = path.join(__dirname, '..', 'metrics.csv');
const CONTROL = path.join(__dirname, '..', 'control.txt');

app.use(cors());
app.use(express.json());

let reports         = [];
let transferStartMs = null;
let transferNum     = 0;

// ── Write control.txt ─────────────────────────────────────────────────────────
// Node always writes this file — the C++ client only reads it.
// By writing it on startup we ensure it is owned by the normal user
// BEFORE sudo ./client is launched inside Mininet. That way root can
// read it but can never take ownership away from Node.
function writeControl(status, bwA, bwB, mode) {
  const content = `status=${status}\nbwA=${bwA}\nbwB=${bwB}\nmode=${mode}\n`;
  fs.writeFileSync(CONTROL, content, { mode: 0o666 });
}

// Create immediately on startup
writeControl('wait', 100, 10, 3);
console.log('[init] control.txt written at', CONTROL);

// ── GET /api/metrics ──────────────────────────────────────────────────────────
app.get('/api/metrics', (req, res) => {
  if (!fs.existsSync(METRICS)) return res.json([]);
  try {
    const results = [];
    const raw = fs.readFileSync(METRICS, 'utf8');
    Readable.from(raw)
      .pipe(csv())
      .on('data', row => results.push({
        id:             results.length + 1,
        Timestamp:      row.Timestamp,
        EventType:      row.EventType,
        SequenceNumber: row.SequenceNumber,
        Path:           row.Path,
        RTT_ms:         row.RTT_ms || '0',
      }))
      .on('end',   () => res.json(results))
      .on('error', () => res.json([]));
  } catch (_) { res.json([]); }
});

// ── POST /api/control  (called by React dashboard) ────────────────────────────
app.post('/api/control', (req, res) => {
  const { status, bwA, bwB, mode } = req.body;

  if (status === 'start') {
    transferStartMs = Date.now();
    transferNum++;
    console.log(`[control] Transfer #${transferNum} started  mode=${mode}`);
  }

  writeControl(
    status !== undefined ? status : 'wait',
    bwA    !== undefined ? bwA    : 100,
    bwB    !== undefined ? bwB    : 10,
    mode   !== undefined ? mode   : 3,
  );
  console.log(`[control] status=${status} bwA=${bwA} bwB=${bwB} mode=${mode}`);
  res.json({ ok: true });
});

// ── GET /api/reports ──────────────────────────────────────────────────────────
app.get('/api/reports', (req, res) => res.json(reports));

// ── POST /api/reports ─────────────────────────────────────────────────────────
app.post('/api/reports', (req, res) => {
  const report = {
    ...req.body,
    id:          Date.now(),
    transferNum,
    startMs:     transferStartMs,
    timestamp:   new Date().toLocaleString(),
  };
  reports.unshift(report);
  console.log(`[report] #${report.transferNum} — ${report.transferTime_ms} ms`);
  res.json({ ok: true, report });
});

app.listen(PORT, () =>
  console.log(`Dashboard backend on http://localhost:${PORT}`)
);
