import React, { useState, useEffect, useRef } from 'react';
import axios from 'axios';

const MODE_OPTIONS = [
  { value: 0, label: 'Heuristic',     color: '#7c3aed', desc: 'Score-based (BW/RTT/loss)' },
  { value: 1, label: 'Round-Robin',   color: '#64748b', desc: 'Alternates paths evenly' },
  { value: 2, label: 'Lowest RTT',    color: '#0891b2', desc: 'Greedy: always picks fastest path' },
  { value: 3, label: 'Q-Learning',    color: '#16a34a', desc: 'ML-trained adaptive scheduler' },
];

const STAT_CARD = {
  background: '#1e293b',
  borderRadius: '8px',
  padding: '12px 16px',
  color: 'white',
  flex: 1,
  minWidth: '100px',
};

function StatCard({ label, value, color }) {
  return (
    <div style={STAT_CARD}>
      <div style={{ fontSize: '11px', color: '#94a3b8', marginBottom: '4px' }}>{label}</div>
      <div style={{ fontSize: '20px', fontWeight: 'bold', color: color || 'white' }}>{value}</div>
    </div>
  );
}

function ReportTable({ reports }) {
  if (reports.length === 0) {
    return (
      <div style={{ textAlign: 'center', color: '#888', padding: '40px 0', fontStyle: 'italic' }}>
        No transfers completed yet. Run a transmission to see the report.
      </div>
    );
  }
  return (
    <div>
      {reports.map((r, idx) => {
        const modeLabel = MODE_OPTIONS.find(m => m.value === r.schedulerMode)?.label || 'Unknown';
        const modeColor = MODE_OPTIONS.find(m => m.value === r.schedulerMode)?.color || '#888';
        const totalSent = r.sentA + r.sentB;
        const pctA = totalSent ? ((r.sentA / totalSent) * 100).toFixed(1) : 0;
        const pctB = totalSent ? ((r.sentB / totalSent) * 100).toFixed(1) : 0;
        const timeStr = r.transferTime_ms >= 1000
          ? (r.transferTime_ms / 1000).toFixed(2) + ' s'
          : r.transferTime_ms + ' ms';

        return (
          <div key={r.id} style={{
            border: idx === 0 ? '2px solid #16a34a' : '1px solid #e2e8f0',
            borderRadius: '10px', padding: '16px 20px', marginBottom: '16px',
            background: idx === 0 ? '#f0fdf4' : 'white',
          }}>
            {/* Header row */}
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: '12px', flexWrap: 'wrap', gap: '8px' }}>
              <div style={{ display: 'flex', alignItems: 'center', gap: '10px' }}>
                <span style={{ fontSize: '15px', fontWeight: 'bold' }}>Transfer #{r.transferNum}</span>
                {idx === 0 && (
                  <span style={{ background: '#16a34a', color: 'white', fontSize: '11px', padding: '2px 8px', borderRadius: '12px' }}>
                    Latest
                  </span>
                )}
                <span style={{ background: modeColor, color: 'white', fontSize: '11px', padding: '2px 8px', borderRadius: '12px' }}>
                  {modeLabel}
                </span>
              </div>
              <span style={{ fontSize: '12px', color: '#64748b' }}>{r.timestamp}</span>
            </div>

            {/* Stats grid */}
            <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(130px, 1fr))', gap: '10px', marginBottom: '14px' }}>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Transfer time</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: '#0f172a' }}>{timeStr}</div>
              </div>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Throughput</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: '#0f172a' }}>{r.throughput_kbps} kbps</div>
              </div>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Delivery rate</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: r.deliveryRate >= 95 ? '#16a34a' : '#dc2626' }}>
                  {r.deliveryRate}%
                </div>
              </div>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Avg RTT</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: '#0f172a' }}>{r.avgRTT_ms} ms</div>
              </div>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Total packets</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: '#0f172a' }}>{totalSent}</div>
              </div>
              <div style={{ background: '#f8fafc', borderRadius: '6px', padding: '10px 12px', border: '1px solid #e2e8f0' }}>
                <div style={{ fontSize: '11px', color: '#64748b' }}>Timeouts</div>
                <div style={{ fontSize: '18px', fontWeight: 'bold', color: r.timeouts > 0 ? '#dc2626' : '#16a34a' }}>{r.timeouts}</div>
              </div>
            </div>

            {/* Path distribution bar */}
            <div style={{ marginBottom: '6px' }}>
              <div style={{ fontSize: '12px', color: '#64748b', marginBottom: '6px' }}>
                Path distribution — Path A: {r.sentA} pkts ({pctA}%) &nbsp;|&nbsp; Path B: {r.sentB} pkts ({pctB}%)
              </div>
              <div style={{ display: 'flex', borderRadius: '4px', overflow: 'hidden', height: '10px', background: '#e2e8f0' }}>
                {r.sentA > 0 && (
                  <div style={{ width: `${pctA}%`, background: '#2563eb', transition: 'width 0.5s' }} title={`Path A: ${pctA}%`} />
                )}
                {r.sentB > 0 && (
                  <div style={{ width: `${pctB}%`, background: '#ea580c', transition: 'width 0.5s' }} title={`Path B: ${pctB}%`} />
                )}
              </div>
            </div>

            {/* Config row */}
            <div style={{ fontSize: '11px', color: '#94a3b8', marginTop: '8px' }}>
              Config: BW-A {r.bwA} Mbps &nbsp;|&nbsp; BW-B {r.bwB} Mbps
            </div>
          </div>
        );
      })}
    </div>
  );
}

// ── Main App ──────────────────────────────────────────────────────────────────

export default function App() {
  const [events, setEvents]         = useState([]);
  const [frozenEvents, setFrozenEvents] = useState([]);   // snapshot kept after transfer
  const [status, setStatus]         = useState('wait');
  const [bwA, setBwA]               = useState(100);
  const [bwB, setBwB]               = useState(10);
  const [schedMode, setSchedMode]   = useState(3);
  const [autoScroll, setAutoScroll] = useState(true);
  const [activeTab, setActiveTab]   = useState('timeline');
  const [stats, setStats]           = useState({ sentA: 0, sentB: 0, ackCount: 0, timeouts: 0 });
  const [transferTime, setTransferTime] = useState(null);   // ms — shown after done
  const [reports, setReports]       = useState([]);

  const bottomRef            = useRef(null);
  const hasStartedReceiving  = useRef(false);
  const lastKnownEvents      = useRef([]);
  const lastKnownStats       = useRef({ sentA: 0, sentB: 0, ackCount: 0, timeouts: 0 });
  const transferStartMs      = useRef(null);

  // ── Poll metrics CSV ───────────────────────────────────────────────────────
  useEffect(() => {
    const interval = setInterval(() => {
      axios.get('http://localhost:5000/api/metrics', { timeout: 400 })
        .then(res => {
          if (!Array.isArray(res.data)) return;

          if (res.data.length > 0) {
            // Active transfer — update live view
            setEvents(res.data);
            lastKnownEvents.current = res.data;

            const s = { sentA: 0, sentB: 0, ackCount: 0, timeouts: 0 };
            res.data.forEach(ev => {
              if      (ev.EventType === 'SENT'    && ev.Path === 'Path A') s.sentA++;
              else if (ev.EventType === 'SENT'    && ev.Path === 'Path B') s.sentB++;
              else if (ev.EventType === 'ACK')     s.ackCount++;
              else if (ev.EventType === 'TIMEOUT') s.timeouts++;
            });
            setStats(s);
            lastKnownStats.current = s;
            hasStartedReceiving.current = true;

          } else if (hasStartedReceiving.current) {
            // CSV just got wiped by C++ → transfer finished
            const endMs   = Date.now();
            const elapsed = transferStartMs.current ? endMs - transferStartMs.current : 0;

            // Freeze the last snapshot so the timeline stays visible
            setFrozenEvents(lastKnownEvents.current);
            setTransferTime(elapsed);
            setStatus('wait');
            hasStartedReceiving.current = false;

            // Compute and save report
            const lastS  = lastKnownStats.current;
            const evts   = lastKnownEvents.current;
            const totalSent = lastS.sentA + lastS.sentB;
            const FILE_BYTES = 102400;
            const throughput = elapsed > 0
              ? Math.round((FILE_BYTES * 8) / (elapsed / 1000))
              : 0;
            const rttSamples = evts
              .filter(e => e.EventType === 'ACK' && parseFloat(e.RTT_ms) > 0)
              .map(e => parseFloat(e.RTT_ms));
            const avgRTT = rttSamples.length
              ? Math.round(rttSamples.reduce((a, b) => a + b, 0) / rttSamples.length)
              : 0;
            const deliveryRate = totalSent > 0
              ? Math.round((lastS.ackCount / totalSent) * 100)
              : 0;

            const newReport = {
              schedulerMode:    schedMode,
              bwA, bwB,
              sentA:            lastS.sentA,
              sentB:            lastS.sentB,
              ackCount:         lastS.ackCount,
              timeouts:         lastS.timeouts,
              transferTime_ms:  elapsed,
              throughput_kbps:  Math.round(throughput / 1000),
              avgRTT_ms:        avgRTT,
              deliveryRate,
            };

            // Persist to backend so reports survive page refresh
            axios.post('http://localhost:5000/api/reports', newReport)
              .then(r => {
                if (r.data?.report) {
                  setReports(prev => [r.data.report, ...prev]);
                  setActiveTab('report'); // auto-switch to report tab
                }
              })
              .catch(() => {
                // If backend unavailable, keep in frontend state only
                setReports(prev => [{
                  ...newReport,
                  id: Date.now(),
                  transferNum: prev.length + 1,
                  timestamp: new Date().toLocaleString(),
                }, ...prev]);
                setActiveTab('report');
              });
          }
        })
        .catch(err => {
          if (err.code !== 'ECONNABORTED' && err.message !== 'Network Error')
            console.error('Dashboard error:', err.message);
        });
    }, 500);
    return () => clearInterval(interval);
  }, [schedMode, bwA, bwB]);  // eslint-disable-line

  // Load existing reports from backend on mount
  useEffect(() => {
    axios.get('http://localhost:5000/api/reports')
      .then(r => { if (Array.isArray(r.data)) setReports(r.data); })
      .catch(() => {});
  }, []);

  useEffect(() => {
    if (autoScroll) bottomRef.current?.scrollIntoView({ behavior: 'smooth' });
  }, [events, autoScroll]);

  const sendControlUpdate = (newStatus, newBwA, newBwB, newMode) => {
    axios.post('http://localhost:5000/api/control', {
      status: newStatus, bwA: newBwA, bwB: newBwB, mode: newMode,
    }).catch(err => console.error('Control update failed', err));
  };

  const handleStart = () => {
    // Clear previous transfer data before starting a new one
    setEvents([]);
    setFrozenEvents([]);
    setTransferTime(null);
    setStats({ sentA: 0, sentB: 0, ackCount: 0, timeouts: 0 });
    lastKnownEvents.current = [];
    lastKnownStats.current  = { sentA: 0, sentB: 0, ackCount: 0, timeouts: 0 };
    transferStartMs.current = Date.now();

    setStatus('start');
    setActiveTab('timeline');
    sendControlUpdate('start', bwA, bwB, schedMode);
  };

  const currentMode = MODE_OPTIONS.find(m => m.value === schedMode) || MODE_OPTIONS[3];

  // What to render in the timeline: live events OR frozen snapshot after transfer
  const displayEvents = events.length > 0 ? events : frozenEvents;
  const transferDone  = status === 'wait' && frozenEvents.length > 0 && events.length === 0;

  const timeStr = transferTime !== null
    ? transferTime >= 1000
      ? (transferTime / 1000).toFixed(2) + ' s'
      : transferTime + ' ms'
    : null;

  // ── Render ─────────────────────────────────────────────────────────────────
  return (
    <div style={{ padding: '20px', fontFamily: 'monospace', maxWidth: '900px', margin: '0 auto' }}>
      <h2 style={{ textAlign: 'center', marginBottom: '16px' }}>MP-QUIC Dashboard — ML Scheduler</h2>

      {/* ── CONTROL PANEL ── */}
      <div style={{ background: '#f3f4f6', padding: '18px 20px', borderRadius: '10px', marginBottom: '16px' }}>
        <div style={{ display: 'flex', gap: '20px', alignItems: 'flex-start', marginBottom: '14px', flexWrap: 'wrap' }}>

          <button onClick={handleStart} disabled={status === 'start'}
            style={{
              padding: '10px 22px', fontSize: '15px', fontWeight: 'bold',
              background: status === 'start' ? '#9ca3af' : currentMode.color,
              color: 'white', border: 'none', borderRadius: '7px',
              cursor: status === 'start' ? 'not-allowed' : 'pointer', whiteSpace: 'nowrap',
            }}>
            {status === 'start' ? '⏳ Transmitting…' : '▶ START TRANSFER'}
          </button>

          <div style={{ flex: 1, minWidth: '240px' }}>
            <div style={{ fontWeight: 'bold', fontSize: '13px', marginBottom: '6px' }}>Scheduler Mode</div>
            <div style={{ display: 'flex', gap: '6px', flexWrap: 'wrap' }}>
              {MODE_OPTIONS.map(m => (
                <button key={m.value}
                  onClick={() => { setSchedMode(m.value); sendControlUpdate(status, bwA, bwB, m.value); }}
                  title={m.desc}
                  style={{
                    padding: '5px 11px', fontSize: '12px', borderRadius: '5px',
                    border: `2px solid ${m.color}`,
                    background: schedMode === m.value ? m.color : 'white',
                    color:      schedMode === m.value ? 'white' : m.color,
                    cursor: 'pointer', fontFamily: 'monospace',
                    fontWeight: schedMode === m.value ? 'bold' : 'normal',
                  }}>
                  {m.label}
                </button>
              ))}
            </div>
            <div style={{ fontSize: '11px', color: '#555', marginTop: '4px' }}>
              Active: <strong style={{ color: currentMode.color }}>{currentMode.label}</strong> — {currentMode.desc}
            </div>
          </div>
        </div>

        <div style={{ display: 'flex', gap: '40px', flexWrap: 'wrap' }}>
          <div>
            <label style={{ fontWeight: 'bold', fontSize: '13px' }}>Path A (Wi-Fi): {bwA} Mbps</label><br />
            <input type="range" min="1" max="150" value={bwA}
              onChange={e => { setBwA(e.target.value); sendControlUpdate(status, e.target.value, bwB, schedMode); }} />
          </div>
          <div>
            <label style={{ fontWeight: 'bold', fontSize: '13px' }}>Path B (Cellular): {bwB} Mbps</label><br />
            <input type="range" min="1" max="50" value={bwB}
              onChange={e => { setBwB(e.target.value); sendControlUpdate(status, bwA, e.target.value, schedMode); }} />
          </div>
        </div>
      </div>

      {/* ── STATS BAR ── */}
      <div style={{ display: 'flex', gap: '10px', marginBottom: '14px', flexWrap: 'wrap' }}>
        <StatCard label="Path A sent"   value={stats.sentA}    color="#60a5fa" />
        <StatCard label="Path B sent"   value={stats.sentB}    color="#fb923c" />
        <StatCard label="ACKs received" value={stats.ackCount} color="#4ade80" />
        <StatCard label="Timeouts"      value={stats.timeouts} color={stats.timeouts > 0 ? '#f87171' : '#4ade80'} />
        <StatCard
          label={transferDone ? 'Transfer time' : 'Status'}
          value={
            transferDone && timeStr
              ? timeStr
              : status === 'start' ? 'Running…' : 'Idle'
          }
          color={transferDone ? '#facc15' : status === 'start' ? '#4ade80' : '#94a3b8'}
        />
      </div>

      {/* ── Completion banner ── */}
      {transferDone && timeStr && (
        <div style={{
          background: '#f0fdf4', border: '1px solid #86efac', borderRadius: '8px',
          padding: '10px 16px', marginBottom: '14px', display: 'flex',
          justifyContent: 'space-between', alignItems: 'center', fontSize: '14px',
        }}>
          <span>
            <strong style={{ color: '#16a34a' }}>Transfer complete!</strong>&nbsp;
            Total time: <strong>{timeStr}</strong> &nbsp;|&nbsp;
            {stats.sentA + stats.sentB} packets &nbsp;|&nbsp;
            {stats.ackCount} ACKs &nbsp;|&nbsp;
            Mode: <strong style={{ color: currentMode.color }}>{currentMode.label}</strong>
          </span>
          <span style={{ color: '#16a34a', fontSize: '12px' }}>Report saved →</span>
        </div>
      )}

      {/* ── TABS ── */}
      <div style={{ display: 'flex', gap: '0', marginBottom: '0', borderBottom: '2px solid #e2e8f0' }}>
        {['timeline', 'report'].map(tab => (
          <button key={tab} onClick={() => setActiveTab(tab)}
            style={{
              padding: '9px 22px', fontSize: '14px', fontWeight: activeTab === tab ? 'bold' : 'normal',
              background: 'transparent', border: 'none', cursor: 'pointer',
              borderBottom: activeTab === tab ? '3px solid #0f172a' : '3px solid transparent',
              marginBottom: '-2px', color: activeTab === tab ? '#0f172a' : '#64748b',
            }}>
            {tab === 'timeline'
              ? `Timeline${displayEvents.length > 0 ? ` (${displayEvents.length})` : ''}`
              : `Reports${reports.length > 0 ? ` (${reports.length})` : ''}`}
          </button>
        ))}
      </div>

      {/* ── TAB: TIMELINE ── */}
      {activeTab === 'timeline' && (
        <>
          <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', padding: '10px 0 8px' }}>
            <div style={{ display: 'flex', gap: '20px', fontWeight: 'bold', fontSize: '14px' }}>
              <span>Client</span>
            </div>
            <label style={{ fontSize: '12px', cursor: 'pointer', display: 'inline-flex', alignItems: 'center', gap: '5px' }}>
              <input type="checkbox" checked={autoScroll} onChange={e => setAutoScroll(e.target.checked)} />
              Auto-scroll
            </label>
            <div style={{ fontWeight: 'bold', fontSize: '14px' }}>Server</div>
          </div>

          <div style={{
            display: 'flex', flexDirection: 'column', gap: '15px',
            height: '460px', overflowY: 'auto', padding: '15px',
            border: '1px solid #e2e8f0', borderRadius: '8px', backgroundColor: '#fafafa',
          }}>
            {displayEvents.length === 0 ? (
              <div style={{ textAlign: 'center', color: '#888', marginTop: '20px', fontStyle: 'italic' }}>
                {status === 'start'
                  ? 'Receiving packets…'
                  : 'Awaiting transmission — click ▶ START TRANSFER.'}
              </div>
            ) : (
              displayEvents.map(ev => {
                const isA   = ev.Path === 'Path A';
                const color = isA ? '#2563eb' : '#ea580c';
                return (
                  <div key={ev.id} style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', fontSize: '14px' }}>
                    <div style={{ width: '22%', color: ev.EventType === 'TIMEOUT' ? '#dc2626' : '#0f172a', fontWeight: ev.EventType === 'TIMEOUT' ? 'bold' : 'normal' }}>
                      {ev.EventType === 'SENT'    && `Send Pkt ${ev.SequenceNumber}`}
                      {ev.EventType === 'TIMEOUT' && `Drop Pkt ${ev.SequenceNumber}!`}
                    </div>
                    <div style={{ width: '56%', position: 'relative', height: '2px', backgroundColor: ev.EventType === 'TIMEOUT' ? 'transparent' : color }}>
                      {ev.EventType === 'SENT' && (
                        <div style={{ position: 'absolute', right: '-5px', top: '-4px', width: 0, height: 0, borderTop: '5px solid transparent', borderBottom: '5px solid transparent', borderLeft: `10px solid ${color}` }} />
                      )}
                      {ev.EventType === 'ACK' && (
                        <div style={{ position: 'absolute', left: '-5px', top: '-4px', width: 0, height: 0, borderTop: '5px solid transparent', borderBottom: '5px solid transparent', borderRight: `10px solid ${color}` }} />
                      )}
                      <div style={{ position: 'absolute', top: '-20px', width: '100%', textAlign: 'center', color, fontWeight: 'bold', fontSize: '12px' }}>
                        {ev.Path}{ev.EventType === 'TIMEOUT' ? ' (Failed)' : ''}
                        {ev.EventType === 'ACK' && ev.RTT_ms && parseFloat(ev.RTT_ms) > 0
                          ? ` • ${parseFloat(ev.RTT_ms).toFixed(1)}ms` : ''}
                      </div>
                    </div>
                    <div style={{ width: '22%', textAlign: 'right', fontSize: '14px' }}>
                      {ev.EventType === 'ACK' && `ACK Pkt ${ev.SequenceNumber}`}
                    </div>
                  </div>
                );
              })
            )}
            <div ref={bottomRef} />
          </div>

          {transferDone && (
            <div style={{ textAlign: 'center', padding: '8px', fontSize: '12px', color: '#64748b', borderTop: '1px solid #e2e8f0' }}>
              Showing completed transfer — data will clear when next transfer starts
            </div>
          )}
        </>
      )}

      {/* ── TAB: REPORTS ── */}
      {activeTab === 'report' && (
        <div style={{ paddingTop: '16px' }}>
          <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: '14px' }}>
            <span style={{ fontWeight: 'bold', fontSize: '15px' }}>Transfer Reports</span>
            {reports.length > 0 && (
              <span style={{ fontSize: '12px', color: '#64748b' }}>
                {reports.length} transfer{reports.length > 1 ? 's' : ''} recorded
              </span>
            )}
          </div>
          <ReportTable reports={reports} />
        </div>
      )}
    </div>
  );
}
