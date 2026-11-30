/* ==========================================================================
   triage — Keyboard-First Diagnostic TUI Prototype (v3)
   Implements:
   - Zero-Conflict Unified Keymap (Tab + g-jump, Arrows + hjkl, [/] lens, / filter)
   - Strict Single-Panel Focus Ring + Context-Aware Dynamic Footer
   - 3-Tier High-Core-Count CPU View (Split Heatmap + Numeric Grid + Sortable Table)
   - Universal '/' Filter across ALL 4 workspaces
   - Declarative Health Banner + Time-Travel Replay + Baseline Diff
   ========================================================================== */

const SPARK_CHARS = ['▁', '▂', '▃', '▄', '▅', '▆', '▇', '█'];

const HARDWARE_CAPABILITIES = {
  laptop: {
    id: 'laptop',
    host: 'tanzim@fedora44',
    cpuModel: 'Intel Core i5-8300H',
    cores: 4,
    threads: 8,
    numaNodes: 1,
    hasBattery: true,
    batteryPct: 80,
    batteryWatts: -14.2,
    batteryState: 'AC · Not charging',
    ramTotal: 15.5,
    swapTotal: 11.6,
    gpus: [
      { id: 'GPU0', name: 'NVIDIA GTX 1050 Ti', util: 14, vramUsed: 0.6, vramTotal: 4.0, temp: 49, power: 12 },
      { id: 'GPU1', name: 'Intel UHD 630', util: 6, vramUsed: 0.3, vramTotal: 1.5, temp: 47, power: 4 }
    ],
    disks: [
      { dev: 'nvme0n1p3', mount: '/, /home', fs: 'btrfs (deduped)', used: 157, total: 236, readMB: 4.2, writeMB: 11.8, latMs: 0.9, smart: 'OK · 41°C' },
      { dev: 'nvme0n1p2', mount: '/boot', fs: 'ext4', used: 0.45, total: 1.9, readMB: 0, writeMB: 0, latMs: 0.1, smart: 'OK', hiddenDefault: true }
    ],
    nets: [
      { name: 'enp3s0', state: 'UP', ip: '192.168.0.101', rxKB: 245, txKB: 48 },
      { name: 'wlo1', state: 'DOWN', ip: '—', rxKB: 0, txKB: 0, hiddenDefault: true },
      { name: 'docker0', state: 'DOWN', ip: '172.17.0.1', rxKB: 0, txKB: 0, hiddenDefault: true },
      { name: 'br-deb2f82aa59c', state: 'UP', ip: '172.24.0.1', rxKB: 0, txKB: 0, hiddenDefault: true }
    ],
    sensors: [
      { cat: 'CPU', name: 'CPU Package', val: 68, max: 74, crit: 95, unit: '°C' },
      { cat: 'CPU', name: 'Core 0–3 avg', val: 64, max: 71, crit: 95, unit: '°C', detailOnly: true },
      { cat: 'GPU', name: 'NVIDIA Core', val: 49, max: 56, crit: 90, unit: '°C' },
      { cat: 'Storage', name: 'NVMe0 Composite', val: 41, max: 46, crit: 75, unit: '°C' },
      { cat: 'Cooling', name: 'Chassis Fan', val: 2350, max: 4800, crit: 6000, unit: ' RPM' }
    ]
  },
  workstation: {
    id: 'workstation',
    host: 'eng-ws01@archlinux',
    cpuModel: 'AMD Threadripper PRO 7975WX',
    cores: 32,
    threads: 64,
    numaNodes: 1,
    ccds: 4,
    hasBattery: false,
    ramTotal: 128.0,
    swapTotal: 16.0,
    gpus: [
      { id: 'GPU0', name: 'NVIDIA RTX 4090', util: 76, vramUsed: 18.4, vramTotal: 24.0, temp: 69, power: 318 },
      { id: 'GPU1', name: 'NVIDIA RTX 4090', util: 58, vramUsed: 14.2, vramTotal: 24.0, temp: 64, power: 265 }
    ],
    disks: [
      { dev: 'nvme0n1', mount: '/', fs: 'ext4', used: 812, total: 2000, readMB: 62.4, writeMB: 148.0, latMs: 0.4, smart: 'OK · 44°C' },
      { dev: 'nvme1n1', mount: '/models', fs: 'xfs', used: 3120, total: 4000, readMB: 410.0, writeMB: 12.2, latMs: 0.7, smart: 'OK · 52°C' },
      { dev: 'nvme2n1', mount: '/scratch', fs: 'xfs', used: 420, total: 2000, readMB: 18.1, writeMB: 92.4, latMs: 0.5, smart: 'OK · 46°C' }
    ],
    nets: [
      { name: 'enp8s0 (10GbE)', state: 'UP', ip: '10.0.4.21', rxKB: 18400, txKB: 6200 },
      { name: 'wg0', state: 'UP', ip: '10.200.0.4', rxKB: 320, txKB: 180 },
      { name: 'docker0', state: 'UP', ip: '172.17.0.1', rxKB: 14, txKB: 9, hiddenDefault: true }
    ],
    sensors: [
      { cat: 'CPU', name: 'Tctl / CCD0–3', val: 66, max: 79, crit: 95, unit: '°C' },
      { cat: 'GPU', name: '2× RTX 4090 (hot)', val: 74, max: 83, crit: 90, unit: '°C' },
      { cat: 'Storage', name: 'NVMe Array (3)', val: 52, max: 58, crit: 75, unit: '°C' },
      { cat: 'VRM/Board', name: 'VRM MOS · Chipset', val: 56, max: 62, crit: 105, unit: '°C' },
      { cat: 'Memory', name: 'DDR5 DIMMs (8)', val: 48, max: 52, crit: 70, unit: '°C' },
      { cat: 'Cooling', name: 'AIO Pump + 8 Fans', val: 1680, max: 2400, crit: 5000, unit: ' RPM' },
      { cat: 'Power', name: 'Total Package+GPU', val: 765, max: 980, crit: 1200, unit: 'W' }
    ]
  },
  server: {
    id: 'server',
    host: 'prod-eu-04@ubuntu24',
    cpuModel: '2× AMD EPYC 9354 (Headless)',
    cores: 64,
    threads: 128,
    numaNodes: 2,
    hasBattery: false,
    ramTotal: 512.0,
    swapTotal: 0.0,
    gpus: [],
    disks: [
      { dev: 'md0', mount: '/', fs: 'ext4 (RAID1)', used: 48, total: 240, readMB: 1.4, writeMB: 8.2, latMs: 0.3, smart: 'OK · 34°C' },
      { dev: 'nvme1n1', mount: '/var/lib/pg', fs: 'xfs', used: 2840, total: 7680, readMB: 215.0, writeMB: 340.5, latMs: 1.2, smart: 'OK · 42°C' }
    ],
    nets: [
      { name: 'bond0 (25GbE)', state: 'UP', ip: '10.12.0.14', rxKB: 94200, txKB: 128400 },
      { name: 'cni0', state: 'UP', ip: '10.244.1.1', rxKB: 42100, txKB: 38900 },
      { name: 'veth98a1c', state: 'UP', ip: '—', rxKB: 0, txKB: 0, hiddenDefault: true }
    ],
    sensors: [
      { cat: 'CPU', name: 'Socket 0 / 1', val: 58, max: 63, crit: 90, unit: '°C' },
      { cat: 'Storage', name: 'Enterprise NVMe (2)', val: 42, max: 45, crit: 70, unit: '°C' },
      { cat: 'VRM/Board', name: 'Inlet / Exhaust', val: 29, max: 33, crit: 45, unit: '°C' },
      { cat: 'Cooling', name: 'Server Fans (6)', val: 5400, max: 7200, crit: 12000, unit: ' RPM' },
      { cat: 'Power', name: 'Dual PSU Draw', val: 412, max: 520, crit: 800, unit: 'W' }
    ]
  }
};

const BASE_PROCESSES = [
  {
    pid: 900921, app: 'msedge', user: 'tanzim', state: 'S', cpu: 18.4, memMB: 1420, ioMB: 1.8, fds: 312, fdLimit: 4096,
    port: null, container: null, cmd: '/opt/microsoft/msedge/msedge --enable-features=UseOzonePlatform',
    children: [
      { pid: 900921, name: 'msedge (browser)', cpu: 7.2, memMB: 410, state: 'S' },
      { pid: 945233, name: 'msedge --type=renderer', cpu: 5.8, memMB: 520, state: 'R' },
      { pid: 945252, name: 'msedge --type=gpu-process', cpu: 3.1, memMB: 280, state: 'S' },
      { pid: 946668, name: 'msedge --type=utility', cpu: 2.3, memMB: 210, state: 'S' }
    ]
  },
  {
    pid: 174578, app: 'opencode', user: 'tanzim', state: 'R', cpu: 9.2, memMB: 681, ioMB: 0.4, fds: 148, fdLimit: 4096,
    port: ':4096', container: null, cmd: 'opencode --agent-harness /home/tanzim/project/btest',
    children: [
      { pid: 174578, name: 'opencode (tui)', cpu: 4.8, memMB: 466, state: 'R' },
      { pid: 191903, name: 'opencode-lsp-worker', cpu: 4.4, memMB: 215, state: 'S' }
    ]
  },
  {
    pid: 4120, app: 'nextrush-api', user: 'tanzim', state: 'R', cpu: 6.4, memMB: 245, ioMB: 2.2, fds: 842, fdLimit: 1024,
    port: ':3000', container: 'nextrush-dev', cgroupMemLimitMB: 512,
    cmd: 'bun run src/server.ts --port 3000',
    children: []
  },
  {
    pid: 4821, app: 'postgres', user: 'postgres', state: 'S', cpu: 3.2, memMB: 488, ioMB: 14.5, fds: 214, fdLimit: 4096,
    port: ':5432', container: 'pg-local-16', cgroupMemLimitMB: 512,
    cmd: 'postgres -D /var/lib/postgresql/data -c max_connections=200',
    children: [
      { pid: 4821, name: 'postgres (postmaster)', cpu: 0.8, memMB: 180, state: 'S' },
      { pid: 4890, name: 'postgres: walwriter', cpu: 1.4, memMB: 168, state: 'S' },
      { pid: 4912, name: 'postgres: checkpointer', cpu: 1.0, memMB: 140, state: 'S' }
    ]
  },
  {
    pid: 5102, app: 'redis-server', user: 'redis', state: 'S', cpu: 1.1, memMB: 84, ioMB: 0.2, fds: 64, fdLimit: 10000,
    port: ':6379', container: 'redis-cache', cgroupMemLimitMB: 256,
    cmd: 'redis-server *:6379 --save 60 1',
    children: []
  },
  {
    pid: 195820, app: 'cargo', user: 'tanzim', state: 'S', cpu: 4.5, memMB: 620, ioMB: 6.1, fds: 96, fdLimit: 4096,
    port: null, container: null, cmd: 'cargo build --release --workspace',
    children: []
  },
  {
    pid: 1958203, app: 'triage', user: 'tanzim', state: 'S', cpu: 0.3, memMB: 11.4, ioMB: 0.0, fds: 18, fdLimit: 1024,
    port: null, container: null, cmd: './triage (hand-rolled C++20 · <0.5% CPU)',
    children: []
  },
  {
    pid: 1922027, app: 'kworker/u32:10', user: 'root', state: 'I', cpu: 0.1, memMB: 0, ioMB: 0.0, fds: 0, fdLimit: 0,
    port: null, container: null, isKernel: true, cmd: '[kworker/u32:10-btrfs-endio-write]',
    children: []
  }
];

/* ---------- Unified State ---------- */
const state = {
  hwKey: 'laptop',
  scenario: 'nominal',
  tab: 1,                  // 1: Overview, 2: Workloads, 3: Hardware, 4: I/O & Net
  focusedPanel: 'procs',   // 'cpu' | 'gpu' | 'mem' | 'disk' | 'net' | 'procs' | 'thermals'
  zoomPanel: null,         // null or panel id
  cpuView: 'heatmap',      // 'heatmap' | 'grid' | 'table' (for >16T; auto bars for <=16T)
  selectedCore: 0,
  lens: 'apps',            // 'apps' | 'containers' | 'ports' | 'tree'
  bpMode: 'auto',
  filter: '',
  filterPromptOpen: false,
  goJumpPending: false,
  selectedPid: 900921,
  subCursor: { gpu: 0, mem: 0, disk: 0, net: 0, thermals: 0 },
  expandedPids: new Set(),
  pausedPids: new Set(),
  killedPids: new Set(),
  orderLocked: false,
  showKernel: false,
  showHiddenNetDisk: false,
  baseline: null,
  replayMode: false,
  replayIdx: 59,
  history: [],
  drawerMode: null,        // null | 'explain' | 'inspect'
  paletteOpen: false,
  paletteIdx: 0,
  helpOpen: false,
  tick: 0
};

const PANEL_ORDER = ['cpu', 'gpu', 'mem', 'disk', 'net', 'procs', 'thermals'];

function availablePanels(frame) {
  return PANEL_ORDER.filter(p => !(p === 'gpu' && frame.gpus.length === 0));
}

/* ---------- Telemetry Generator ---------- */
function generateFrame(tickOffset = 0) {
  const hw = HARDWARE_CAPABILITIES[state.hwKey];
  const t = state.tick + tickOffset;
  const jitter = (amp) => (Math.sin(t * 0.7) * 0.5 + (Math.random() - 0.5)) * amp;

  let cpuTotal = hw.id === 'workstation' ? 42 : hw.id === 'server' ? 38 : 14;
  let ramUsed = hw.ramTotal * (hw.id === 'server' ? 0.62 : 0.56);
  let swapUsed = hw.swapTotal > 0 ? hw.swapTotal * 0.18 : 0;
  let psiCpu = 0.4, psiMem = 0.2, psiIo = 0.8, swapInMB = 0;

  if (state.scenario === 'mem') {
    ramUsed = hw.ramTotal * 0.96;
    swapUsed = hw.swapTotal > 0 ? hw.swapTotal * 0.84 : 0;
    psiMem = 64.2 + Math.abs(jitter(6));
    psiIo = 28.4;
    swapInMB = 184.5;
    cpuTotal += 24;
  } else if (state.scenario === 'disk') {
    psiIo = 82.6 + Math.abs(jitter(5));
    cpuTotal += 10;
  } else if (state.scenario === 'thermal') {
    cpuTotal = Math.min(96, cpuTotal + 58);
    psiCpu = 18.4;
  }
  cpuTotal = Math.max(2, Math.min(99, +(cpuTotal + jitter(4)).toFixed(1)));

  const procs = BASE_PROCESSES.filter(p => !state.killedPids.has(p.pid)).map(p => {
    const copy = { ...p, children: p.children.map(c => ({ ...c })) };
    if (state.pausedPids.has(copy.pid)) { copy.state = 'T'; copy.cpu = 0; copy.ioMB = 0; return copy; }
    copy.cpu = Math.max(0, +(copy.cpu + jitter(1.8)).toFixed(1));
    copy.memMB = Math.max(0, Math.round(copy.memMB + jitter(6)));
    copy.ioMB = Math.max(0, +(copy.ioMB + jitter(0.6)).toFixed(1));
    if (state.scenario === 'mem' && copy.app === 'cargo') { copy.cpu = 78.4; copy.memMB = Math.round(hw.ramTotal * 1024 * 0.34); copy.state = 'R'; }
    if (state.scenario === 'disk' && copy.app === 'postgres') { copy.state = 'D'; copy.ioMB = 312.4; copy.cpu = 12.1; }
    if (state.scenario === 'thermal' && copy.app === 'cargo') { copy.state = 'R'; copy.cpu = 382.0; }
    return copy;
  });

  // Rich per-core telemetry (pct, usr, sys, iow, ghz, temp, proc)
  const coreDetails = [];
  for (let i = 0; i < hw.threads; i++) {
    let pct = cpuTotal + Math.sin((t + i * 1.3) * 0.6) * 18 + (Math.random() - 0.5) * 14;
    if (state.scenario === 'thermal' && i < Math.min(12, hw.threads)) pct = 91 + Math.random() * 8;
    pct = Math.max(0, Math.min(100, Math.round(pct)));
    const sys = Math.min(pct, Math.round(pct * (state.scenario === 'disk' ? 0.32 : 0.14)));
    const iow = state.scenario === 'disk' && i % 5 === 0 ? Math.min(100 - pct, 22) : 0;
    const usr = Math.max(0, pct - sys);
    const ghz = +(1.2 + (pct / 100) * 2.6).toFixed(2);
    const temp = Math.round(46 + (pct / 100) * (state.scenario === 'thermal' ? 51 : 28));
    const owner = pct > 65 ? procs[i % Math.min(4, procs.length)] : procs[0];
    coreDetails.push({
      id: i,
      numa: hw.numaNodes > 1 ? (i < hw.threads / 2 ? 0 : 1) : 0,
      pct, usr, sys, iow, ghz, temp,
      proc: pct > 12 ? `${owner.app} (${owner.pid})` : 'idle'
    });
  }

  const sensors = hw.sensors.map(s => {
    const copy = { ...s };
    copy.val = copy.unit === '°C' ? +(copy.val + jitter(1.2)).toFixed(1) : Math.round(copy.val + jitter(40));
    if (state.scenario === 'thermal' && copy.cat === 'CPU') { copy.val = 97.2; copy.hot = true; }
    if (state.scenario === 'disk' && copy.cat === 'Storage') { copy.val = 76.4; copy.hot = true; }
    if (copy.val >= copy.crit * 0.9) copy.hot = true;
    else if (copy.val >= copy.crit * 0.8) copy.warn = true;
    return copy;
  }).sort((a, b) => (b.hot ? 2 : b.warn ? 1 : 0) - (a.hot ? 2 : a.warn ? 1 : 0));

  return {
    ts: new Date(Date.now() + tickOffset * 1000),
    cpuTotal,
    coreDetails,
    ramUsed: +ramUsed.toFixed(1),
    ramTotal: hw.ramTotal,
    ramCache: +(hw.ramTotal * 0.24).toFixed(1),
    swapUsed: +swapUsed.toFixed(1),
    swapTotal: hw.swapTotal,
    swapInMB,
    psiCpu: +psiCpu.toFixed(1),
    psiMem: +psiMem.toFixed(1),
    psiIo: +psiIo.toFixed(1),
    procs,
    sensors,
    gpus: hw.gpus.map(g => ({ ...g, util: Math.max(0, Math.min(100, Math.round(g.util + jitter(4)))), temp: Math.round(g.temp + (state.scenario === 'thermal' ? 16 : jitter(1))) })),
    disks: hw.disks.map(d => ({ ...d, readMB: Math.max(0, +(d.readMB + (state.scenario === 'disk' ? 190 : jitter(3))).toFixed(1)), writeMB: Math.max(0, +(d.writeMB + (state.scenario === 'disk' ? 280 : jitter(4))).toFixed(1)), latMs: state.scenario === 'disk' ? +(48.5 + Math.abs(jitter(8))).toFixed(1) : d.latMs })),
    nets: hw.nets.map(n => ({ ...n, rxKB: n.state === 'UP' ? Math.max(0, Math.round(n.rxKB + jitter(n.rxKB * 0.15 + 10))) : 0, txKB: n.state === 'UP' ? Math.max(0, Math.round(n.txKB + jitter(n.txKB * 0.15 + 5))) : 0 }))
  };
}

function seedHistory() {
  state.history = [];
  for (let i = -59; i <= 0; i++) {
    const f = generateFrame(i);
    if (i >= -24 && i <= -20 && state.scenario === 'nominal') {
      f.cpuTotal = 84.5;
      const cargo = f.procs.find(p => p.app === 'cargo');
      if (cargo) { cargo.cpu = 248.0; cargo.state = 'R'; }
    }
    state.history.push(f);
  }
  state.replayIdx = 59;
  state.selectedCore = 0;
}

/* ---------- Formatting ---------- */
const fmtMem = (mb) => mb <= 0 ? '<span class="ghost">·</span>' : mb >= 1024 ? `${(mb/1024).toFixed(1)}<span class="unit">G</span>` : `${Math.round(mb)}<span class="unit">M</span>`;
const fmtRate = (mb) => mb <= 0.05 ? '<span class="ghost">·</span>' : `${mb.toFixed(1)}<span class="unit">M/s</span>`;
const fmtNetKB = (kb) => kb <= 0 ? '<span class="ghost">·</span>' : kb >= 1024 ? `${(kb/1024).toFixed(1)}<span class="unit">M/s</span>` : `${Math.round(kb)}<span class="unit">K/s</span>`;
const fmtState = (s) => s === 'R' ? '<span class="state-badge ok">R</span>' : s === 'D' ? '<span class="state-badge red">D</span>' : s === 'T' ? '<span class="state-badge amber">T</span>' : '<span class="state-badge ghost">·</span>';
const padCore = (id, total) => String(id).padStart(total >= 100 ? 3 : 2, '0');
const heatClass = (p) => p < 8 ? 'hm-0' : p < 25 ? 'hm-1' : p < 50 ? 'hm-2' : p < 75 ? 'hm-3' : p < 90 ? 'hm-4' : 'hm-5';

function makeSparkline(values) {
  const slice = values.slice(-24);
  const min = Math.min(...slice);
  const max = Math.max(...slice);
  const span = Math.max(10, max - min);
  return {
    str: slice.map(v => SPARK_CHARS[Math.max(0, Math.min(7, Math.floor(((v - min) / span) * 7.99)))]).join(''),
    range: `${Math.round(min)}–${Math.round(max)}%`
  };
}

const currentFrame = () => state.history[state.replayMode ? state.replayIdx : state.history.length - 1];

/* ---------- Bottleneck Diagnosis ---------- */
function diagnose(frame) {
  const hw = HARDWARE_CAPABILITIES[state.hwKey];
  if (frame.psiMem >= 25 || frame.swapInMB > 50) {
    const c = [...frame.procs].sort((a, b) => b.memMB - a.memMB)[0];
    return { level: 'red', label: '● MEMORY THRASHING', summary: `PSI mem ${frame.psiMem}% · swap-in ${frame.swapInMB.toFixed(0)}M/s · Culprit: ${c.app} (${(c.memMB/1024).toFixed(1)}G)`, culpritPid: c.pid, reason: `RAM saturated (${frame.ramUsed}/${frame.ramTotal} GiB) and active swap-in (${frame.swapInMB.toFixed(0)} MB/s) is stalling tasks.`, action: `Press [f] to focus '${c.app}' (PID ${c.pid}), then [x] to pause (SIGSTOP) or terminate.` };
  }
  if (frame.psiIo >= 30 || frame.procs.some(p => p.state === 'D')) {
    const c = frame.procs.find(p => p.state === 'D') || frame.procs[0];
    return { level: 'red', label: '● DISK I/O STALL', summary: `PSI io ${frame.psiIo}% · 'D' state on ${hw.disks[0].dev} · Culprit: ${c.app} (${c.ioMB}M/s)`, culpritPid: c.pid, reason: `Tasks blocked in uninterruptible I/O sleep ('D' state) with ${frame.disks[0].latMs} ms device latency.`, action: `Press [f] to focus '${c.app}' or [4] to inspect storage queues.` };
  }
  const hot = frame.sensors.find(s => s.hot);
  if (hot) {
    const c = [...frame.procs].sort((a, b) => b.cpu - a.cpu)[0];
    return { level: 'amber', label: '● THERMAL THROTTLING', summary: `${hot.name} ${hot.val}${hot.unit} (crit ${hot.crit}${hot.unit}) · Top load: ${c.app} (${c.cpu}%)`, culpritPid: c.pid, reason: `${hot.name} exceeded thermal limit; hardware governor reduced boost clocks.`, action: `Focus '${c.app}' [f] or inspect cooling rails in [3] Hardware.` };
  }
  return { level: 'nominal', label: '● NOMINAL', summary: '', culpritPid: null, reason: `System healthy. ${frame.ramCache} GiB is reclaimable Linux page cache—zero memory pressure.`, action: `Press 'p' to test Time-Travel Replay (a build spike occurred ~22s ago).` };
}

/* ---------- Panel Renderers ---------- */
function renderCpuPanel(frame, isZoom = false) {
  const hw = HARDWARE_CAPABILITIES[state.hwKey];
  const isFoc = state.focusedPanel === 'cpu';
  const sp = makeSparkline(state.history.map(f => f.cpuTotal));
  const avgUsr = (frame.coreDetails.reduce((a, c) => a + c.usr, 0) / hw.threads).toFixed(1);
  const avgSys = (frame.coreDetails.reduce((a, c) => a + c.sys, 0) / hw.threads).toFixed(1);
  const avgIow = (frame.coreDetails.reduce((a, c) => a + c.iow, 0) / hw.threads).toFixed(1);
  const selCore = frame.coreDetails[state.selectedCore] || frame.coreDetails[0];

  const viewTabs = hw.threads > 16 ? `
    <span class="lens-strip">
      <span class="lens-pill ${state.cpuView === 'heatmap' ? 'active' : ''}" data-cpuview="heatmap">Heatmap</span>
      <span class="lens-pill ${state.cpuView === 'grid' ? 'active' : ''}" data-cpuview="grid">Grid</span>
      <span class="lens-pill ${state.cpuView === 'table' ? 'active' : ''}" data-cpuview="table">Table</span>
      <span class="ghost">[/]</span>
    </span>` : '';

  let bodyInner = '';
  if (hw.threads <= 16) {
    bodyInner = `<div class="cpu-grid-8">` + frame.coreDetails.map(c => `
      <div class="core-cell ${c.id === state.selectedCore && isFoc ? 'selected' : ''}" data-core="${c.id}">
        <span class="core-id">c${c.id}</span>
        <div class="bar-track"><div class="bar-fill ${c.pct > 85 ? 'red' : c.pct > 65 ? 'amber' : ''}" style="width:${c.pct}%"></div></div>
        <span class="core-pct">${c.pct}<span class="unit">%</span></span>
      </div>`).join('') + `</div>`;
  } else if (state.cpuView === 'grid' || (isZoom && state.cpuView === 'heatmap')) {
    const q = state.filter.trim().toLowerCase();
    const list = frame.coreDetails.filter(c => !q || `c${padCore(c.id, hw.threads)}`.includes(q) || `numa${c.numa}`.includes(q) || c.proc.toLowerCase().includes(q));
    bodyInner = `<div class="cpu-num-grid">` + list.map(c => `
      <div class="num-cell ${c.id === state.selectedCore ? 'cursor' : ''}" data-core="${c.id}">
        <span class="muted">c${padCore(c.id, hw.threads)}</span>
        <span class="${c.pct > 88 ? 'red' : c.pct > 65 ? 'amber' : 'ink'}">${c.pct}<span class="unit">%</span></span>
      </div>`).join('') + `</div>`;
  } else if (state.cpuView === 'table') {
    const q = state.filter.trim().toLowerCase();
    const sorted = [...frame.coreDetails]
      .filter(c => !q || `c${padCore(c.id, hw.threads)}`.includes(q) || `numa${c.numa}`.includes(q) || c.proc.toLowerCase().includes(q))
      .sort((a, b) => b.pct - a.pct)
      .slice(0, isZoom ? 64 : 8);
    bodyInner = `
      <div class="table-scroll">
        <table class="tui-table">
          <thead><tr><th>CORE</th><th>NUMA</th><th class="num">TOTAL</th><th class="num">USR</th><th class="num">SYS</th><th class="num">IOW</th><th class="num">FREQ</th><th class="num">TEMP</th><th>TASK</th></tr></thead>
          <tbody>${sorted.map(c => `
            <tr class="${c.id === state.selectedCore ? 'selected' : ''}" data-core="${c.id}">
              <td class="ink">c${padCore(c.id, hw.threads)}</td>
              <td class="muted">N${c.numa}</td>
              <td class="num ${c.pct > 88 ? 'red' : 'ink'}">${c.pct}%</td>
              <td class="num muted">${c.usr}%</td>
              <td class="num muted">${c.sys}%</td>
              <td class="num ${c.iow > 10 ? 'amber' : 'ghost'}">${c.iow}%</td>
              <td class="num muted">${c.ghz}G</td>
              <td class="num ${c.temp > 88 ? 'red' : 'muted'}">${c.temp}°C</td>
              <td class="muted">${c.proc}</td>
            </tr>`).join('')}
          </tbody>
        </table>
      </div>`;
  } else {
    // Tier A: Split Heatmap (8-core CCD chunking) + Real Outlier Telemetry
    const groups = hw.numaNodes > 1 ? hw.numaNodes : (hw.ccds || 2);
    const labelPrefix = hw.numaNodes > 1 ? 'NUMA' : 'CCD';
    const perGroup = Math.ceil(hw.threads / groups);
    const pinnedCount = frame.coreDetails.filter(c => c.pct >= 90).length;
    const idleCount = frame.coreDetails.filter(c => c.pct <= 5).length;
    const top4 = [...frame.coreDetails].sort((a, b) => b.pct - a.pct).slice(0, 4);

    const heatmapRows = Array.from({ length: groups }, (_, g) => {
      const slice = frame.coreDetails.slice(g * perGroup, (g + 1) * perGroup);
      const avg = Math.round(slice.reduce((a, b) => a + b.pct, 0) / slice.length);
      const chunks = [];
      for (let i = 0; i < slice.length; i += 8) chunks.push(slice.slice(i, i + 8));
      return `
        <div class="numa-row">
          <span class="numa-label">${labelPrefix} ${g} <b class="ink">${avg}%</b></span>
          <div class="heatmap-blocks">
            ${chunks.map(ch => `<div class="ccd-chunk">${ch.map(c => `<div class="hm-cell ${heatClass(c.pct)} ${c.id === state.selectedCore ? 'cursor' : ''}" data-core="${c.id}" title="c${padCore(c.id, hw.threads)}: ${c.pct}%"></div>`).join('')}</div>`).join('')}
          </div>
        </div>`;
    }).join('');

    bodyInner = `
      <div class="cpu-split">
        <div class="heatmap-wrap">${heatmapRows}</div>
        <div class="cpu-outliers">
          <div class="metric-row"><span class="muted">PINNED ≥90%: <b class="${pinnedCount > 0 ? 'amber' : 'ink'}">${pinnedCount}</b></span><span class="muted">IDLE: <b class="ink">${idleCount}</b></span></div>
          <div class="ghost" style="font-size:10px;margin-top:2px">TOP BUSY CORES</div>
          ${top4.map(c => `
            <div class="metric-row">
              <span class="ink">c${padCore(c.id, hw.threads)}</span>
              <span class="${c.pct > 88 ? 'red' : 'amber'}">${c.pct}%</span>
              <span class="muted">${c.ghz}G</span>
              <span class="${c.temp > 88 ? 'red' : 'muted'}">${c.temp}°C</span>
              <span class="muted" style="max-width:74px;overflow:hidden;text-overflow:ellipsis">${c.proc.split(' ')[0]}</span>
            </div>`).join('')}
        </div>
      </div>`;
  }

  return `
    <section class="panel ${isFoc ? 'focused' : ''}" data-panel="cpu" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head">
        <span class="panel-title">CPU ${viewTabs}</span>
        <span class="panel-meta">${hw.cpuModel} · ${hw.cores}C/${hw.threads}T</span>
      </div>
      <div class="panel-body">
        <div class="metric-row">
          <div>
            <span class="bright" style="font-size:15px;font-weight:700">${frame.cpuTotal.toFixed(1)}<span class="unit">%</span></span>
            <span class="muted" style="margin-left:8px">usr ${avgUsr}% · sys ${avgSys}% · iow ${avgIow}%</span>
          </div>
          <div><span class="spark">${sp.str}</span> <span class="ghost" style="font-size:10.5px">(${sp.range})</span></div>
        </div>
        ${bodyInner}
        <div class="core-telemetry-strip">
          ▸ <b class="ink">Core ${padCore(selCore.id, hw.threads)}</b> (NUMA ${selCore.numa}): <b class="ink">${selCore.pct}%</b> (usr ${selCore.usr}% sys ${selCore.sys}% iow ${selCore.iow}%) · ${selCore.ghz} GHz · ${selCore.temp}°C · <span class="accent">${selCore.proc}</span>
        </div>
      </div>
    </section>`;
}

function renderGpuPanel(frame, isZoom = false) {
  if (!frame.gpus.length) return '';
  const isFoc = state.focusedPanel === 'gpu';
  const rows = frame.gpus.map((g, idx) => {
    const vramPct = Math.round((g.vramUsed / g.vramTotal) * 100);
    return `
      <div class="item-row ${isFoc && state.subCursor.gpu === idx ? 'selected' : ''}" style="flex-direction:column;align-items:stretch;gap:3px">
        <div class="metric-row">
          <span class="ink">${g.id} <span class="muted">${g.name}</span></span>
          <span><b class="${g.temp > 80 ? 'red' : 'ink'}">${g.temp}</b><span class="unit">°C</span> · ${g.power}<span class="unit">W</span></span>
        </div>
        <div class="metric-row" style="font-size:11px">
          <span class="muted" style="width:36px">UTIL</span>
          <div class="bar-track"><div class="bar-fill ${g.util > 85 ? 'amber' : ''}" style="width:${g.util}%"></div></div>
          <span style="width:36px;text-align:right">${g.util}<span class="unit">%</span></span>
          <span class="muted" style="margin-left:6px">VRAM</span>
          <span class="ink">${g.vramUsed}/${g.vramTotal}<span class="unit">G</span></span>
          <span class="ghost">(${vramPct}%)</span>
        </div>
      </div>`;
  }).join('');

  return `
    <section class="panel ${isFoc ? 'focused' : ''}" data-panel="gpu" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head"><span class="panel-title">GPU</span><span class="panel-meta">${frame.gpus.length} adapter${frame.gpus.length > 1 ? 's' : ''}</span></div>
      <div class="panel-body">${rows}</div>
    </section>`;
}

function renderMemoryPanel(frame, isZoom = false) {
  const isFoc = state.focusedPanel === 'mem';
  const ramPct = Math.round((frame.ramUsed / frame.ramTotal) * 100);
  const activePct = Math.max(5, ramPct - Math.round((frame.ramCache / frame.ramTotal) * 100));
  const cachePct = Math.max(0, ramPct - activePct);
  const swapPct = frame.swapTotal > 0 ? Math.round((frame.swapUsed / frame.swapTotal) * 100) : 0;

  return `
    <section class="panel ${isFoc ? 'focused' : ''}" data-panel="mem" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head"><span class="panel-title">Memory</span><span class="panel-meta">${ramPct}% used</span></div>
      <div class="panel-body">
        <div class="item-row ${isFoc && state.subCursor.mem === 0 ? 'selected' : ''}">
          <span class="muted" style="width:36px">RAM</span>
          <div class="bar-track"><div class="bar-fill ${ramPct > 90 ? 'red' : ramPct > 75 ? 'amber' : ''}" style="width:${activePct}%"></div><div class="bar-fill cache" style="width:${cachePct}%"></div></div>
          <span>${frame.ramUsed}<span class="unit">G</span> / ${frame.ramTotal}<span class="unit">G</span></span>
        </div>
        <div class="item-row ${isFoc && state.subCursor.mem === 1 ? 'selected' : ''}">
          <span class="muted" style="width:36px">SWAP</span>
          ${frame.swapTotal > 0
            ? `<div class="bar-track"><div class="bar-fill ${swapPct > 65 ? 'amber' : ''}" style="width:${swapPct}%"></div></div><span>${frame.swapUsed}<span class="unit">G</span> / ${frame.swapTotal}<span class="unit">G</span></span>`
            : `<span class="ghost">disabled (server config)</span>`}
        </div>
        <div class="item-row ${isFoc && state.subCursor.mem === 2 ? 'selected' : ''}" style="font-size:11px">
          <span class="muted">Avail <b class="ink">${Math.max(0, frame.ramTotal - frame.ramUsed).toFixed(1)}G</b></span>
          <span class="muted">Cache <b class="ink">${frame.ramCache}G</b></span>
          <span class="${frame.swapInMB > 10 ? 'red' : 'ghost'}">SwIn ${frame.swapInMB > 0 ? frame.swapInMB.toFixed(0)+'M/s' : '·'}</span>
        </div>
      </div>
    </section>`;
}

function renderDiskPanel(frame, isZoom = false) {
  const isFoc = state.focusedPanel === 'disk';
  const visible = frame.disks.filter(d => state.showHiddenNetDisk || !d.hiddenDefault);
  const hiddenCount = frame.disks.length - visible.length;
  return `
    <section class="panel ${isFoc ? 'focused' : ''}" data-panel="disk" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head"><span class="panel-title">Storage</span><span class="panel-meta">${hiddenCount > 0 ? `+${hiddenCount} hidden (:all)` : 'all mounts'}</span></div>
      <div class="panel-body">
        ${visible.map((d, idx) => {
          const pct = Math.round((d.used / d.total) * 100);
          return `
            <div class="item-row ${isFoc && state.subCursor.disk === idx ? 'selected' : ''}" style="flex-direction:column;align-items:stretch;gap:2px">
              <div class="metric-row" style="font-size:11.5px">
                <span class="ink">${d.mount}</span>
                <div class="bar-track"><div class="bar-fill ${pct > 85 ? 'amber' : ''}" style="width:${pct}%"></div></div>
                <span>${pct}<span class="unit">%</span></span>
              </div>
              <div class="metric-row" style="font-size:10.5px">
                <span class="ghost">${d.dev} · ${d.fs}</span>
                <span class="${d.latMs > 15 ? 'red' : 'muted'}">R:${fmtRate(d.readMB)} W:${fmtRate(d.writeMB)}</span>
              </div>
            </div>`;
        }).join('')}
      </div>
    </section>`;
}

function renderNetPanel(frame, isZoom = false) {
  const isFoc = state.focusedPanel === 'net';
  const visible = frame.nets.filter(n => state.showHiddenNetDisk || !n.hiddenDefault);
  const hiddenCount = frame.nets.length - visible.length;
  return `
    <section class="panel panel-net ${isFoc ? 'focused' : ''}" data-panel="net" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head"><span class="panel-title">Network</span><span class="panel-meta">${hiddenCount > 0 ? `+${hiddenCount} down/docker` : 'all ifaces'}</span></div>
      <div class="panel-body">
        ${visible.map((n, idx) => `
          <div class="item-row ${isFoc && state.subCursor.net === idx ? 'selected' : ''}" style="font-size:11.5px">
            <span><span class="${n.state === 'UP' ? 'ok' : 'ghost'}">●</span> <span class="ink">${n.name}</span></span>
            <span class="muted hide-xs">${n.ip}</span>
            <span><span class="ghost">↓</span>${fmtNetKB(n.rxKB)} <span class="ghost">↑</span>${fmtNetKB(n.txKB)}</span>
          </div>`).join('')}
      </div>
    </section>`;
}

function renderThermalsPanel(frame, isZoom = false) {
  const hw = HARDWARE_CAPABILITIES[state.hwKey];
  const isFoc = state.focusedPanel === 'thermals';
  const visible = frame.sensors.filter(s => !s.detailOnly).slice(0, isZoom ? 20 : 6);
  return `
    <section class="panel panel-thermals ${isFoc ? 'focused' : ''}" data-panel="thermals" style="${isZoom ? 'flex:1' : ''}">
      <div class="panel-head"><span class="panel-title">Thermals &amp; Power</span><span class="panel-meta">rolled up · [3] all</span></div>
      <div class="panel-body">
        ${visible.map((s, idx) => `
          <div class="item-row ${s.hot ? 'hot' : s.warn ? 'warn' : ''} ${isFoc && state.subCursor.thermals === idx ? 'selected' : ''}">
            <span>${s.hot ? '<span class="red">[!]</span> ' : ''}<span class="muted">${s.cat}</span> <span class="ink">${s.name}</span></span>
            <span><b class="${s.hot ? 'red' : s.warn ? 'amber' : 'ink'}">${s.val}</b><span class="unit">${s.unit}</span></span>
          </div>`).join('')}
        ${hw.hasBattery ? `
          <div class="item-row" style="margin-top:auto;border-top:1px solid var(--border);padding-top:5px">
            <span class="muted">Battery <b class="ink">${hw.batteryPct}%</b></span>
            <span class="muted">${hw.batteryWatts}W · ${hw.batteryState}</span>
          </div>` : ''}
      </div>
    </section>`;
}

function getFilteredProcs(frame) {
  let list = frame.procs.filter(p => state.showKernel || !p.isKernel);
  if (state.lens === 'containers') list = list.filter(p => p.container);
  if (state.lens === 'ports') list = list.filter(p => p.port);

  const q = state.filter.trim().toLowerCase();
  if (q) {
    list = list.filter(p =>
      p.app.toLowerCase().includes(q) ||
      String(p.pid).includes(q) ||
      (p.port && p.port.toLowerCase().includes(q)) ||
      (p.container && `@${p.container}`.toLowerCase().includes(q))
    );
  }
  if (!state.orderLocked) list = [...list].sort((a, b) => b.cpu - a.cpu);
  return list;
}

function renderProcessPanel(frame, fullHeight = false) {
  const isFoc = state.focusedPanel === 'procs';
  const list = getFilteredProcs(frame);
  const lenses = [
    { id: 'apps', label: 'Apps' },
    { id: 'containers', label: 'Containers' },
    { id: 'ports', label: 'Ports' },
    { id: 'tree', label: 'Tree' }
  ];

  const lensStrip = `
    <span class="lens-strip">
      ${lenses.map(l => `<span class="lens-pill ${state.lens === l.id ? 'active' : ''}" data-lens="${l.id}">${l.label}</span>`).join('')}
      <span class="ghost">[/]</span>
    </span>`;

  const rowsHtml = list.map(p => {
    const isSel = p.pid === state.selectedPid && isFoc;
    const hasKids = p.children && p.children.length > 0 && (state.lens === 'apps' || state.lens === 'tree');
    const isExp = state.expandedPids.has(p.pid) || state.lens === 'tree';
    const baseProc = state.baseline ? state.baseline.procs.find(bp => bp.pid === p.pid) : null;
    const memDelta = baseProc ? p.memMB - baseProc.memMB : 0;

    let nameCell = `<span class="proc-name">`;
    if (hasKids) nameCell += `<span class="ghost">${isExp ? '▾' : '▸'}</span>`;
    nameCell += `<span class="${p.state === 'D' ? 'red' : 'ink'}">${p.app}</span>`;
    if (p.children.length > 0 && state.lens === 'apps') nameCell += `<span class="count-pill">${p.children.length}</span>`;
    if (p.port) nameCell += `<span class="port-tag">${p.port}</span>`;
    if (state.lens === 'containers' && p.container) {
      const limPct = Math.round((p.memMB / p.cgroupMemLimitMB) * 100);
      nameCell += `<span class="count-pill ${limPct > 85 ? 'amber' : ''}">${p.container} (${limPct}% lim)</span>`;
    }
    nameCell += `</span>`;

    let html = `
      <tr class="${isSel ? 'selected' : ''}" data-pid="${p.pid}">
        <td class="col-p1 muted">${p.pid}</td>
        <td>${nameCell}</td>
        <td class="col-p2">${fmtState(p.state)}</td>
        <td class="num ${p.cpu > 70 ? 'red' : p.cpu > 35 ? 'amber' : 'ink'}">${p.cpu.toFixed(1)}<span class="unit">%</span></td>
        <td class="num">${fmtMem(p.memMB)}${state.baseline && memDelta !== 0 ? ` <span class="${memDelta > 0 ? 'amber' : 'ok'}" style="font-size:10px">${memDelta > 0 ? '+' : ''}${memDelta}M</span>` : ''}</td>
        <td class="num col-p2">${fmtRate(p.ioMB)}</td>
        <td class="num col-p3 ${p.fdLimit && p.fds / p.fdLimit > 0.75 ? 'amber' : 'muted'}">${p.fdLimit ? `${p.fds}/${p.fdLimit}` : '<span class="ghost">·</span>'}</td>
      </tr>`;

    if (hasKids && isExp) {
      html += p.children.map(c => `
        <tr class="child-row" data-pid="${p.pid}">
          <td class="col-p1 ghost">└ ${c.pid}</td>
          <td class="muted">${c.name}</td>
          <td class="col-p2">${fmtState(c.state)}</td>
          <td class="num muted">${c.cpu.toFixed(1)}<span class="unit">%</span></td>
          <td class="num muted">${fmtMem(c.memMB)}</td>
          <td class="num col-p2 ghost">·</td>
          <td class="num col-p3 ghost">·</td>
        </tr>`).join('');
    }
    return html;
  }).join('');

  return `
    <section class="panel ${isFoc ? 'focused' : ''}" data-panel="procs" style="${fullHeight ? 'flex:1' : ''}">
      <div class="panel-head">
        <span class="panel-title">Workloads ${lensStrip}</span>
        <span class="panel-meta">
          ${state.orderLocked ? '<span class="amber">🔒 ORDER LOCKED (Esc)</span> · ' : ''}
          ${list.length} shown ${state.filter ? `· filter "${state.filter}"` : ''}
        </span>
      </div>
      <div class="table-scroll">
        <table class="tui-table">
          <thead>
            <tr>
              <th class="col-p1">PID</th>
              <th>PROCESS / APP</th>
              <th class="col-p2">ST</th>
              <th class="num">CPU%</th>
              <th class="num">MEM</th>
              <th class="num col-p2">DISK I/O</th>
              <th class="num col-p3">FDs</th>
            </tr>
          </thead>
          <tbody>
            ${rowsHtml || `<tr><td colspan="7" class="muted" style="text-align:center;padding:18px">No matching workloads for "${state.filter}" (Esc to clear)</td></tr>`}
          </tbody>
        </table>
      </div>
    </section>`;
}

/* ---------- Workspace & Context Footer Rendering ---------- */
function renderWorkspace(frame) {
  const vp = document.getElementById('workspace-viewport');
  const hw = HARDWARE_CAPABILITIES[state.hwKey];

  // Zoomed Panel Override (Enter or z)
  if (state.zoomPanel) {
    const map = {
      cpu: () => renderCpuPanel(frame, true),
      gpu: () => renderGpuPanel(frame, true),
      mem: () => renderMemoryPanel(frame, true),
      disk: () => renderDiskPanel(frame, true),
      net: () => renderNetPanel(frame, true),
      procs: () => renderProcessPanel(frame, true),
      thermals: () => renderThermalsPanel(frame, true)
    };
    vp.innerHTML = (map[state.zoomPanel] || map.procs)();
    bindDynamicHandlers(frame);
    return;
  }

  if (state.tab === 1) {
    vp.innerHTML = `
      <div class="xs-summary">
        <span>CPU <b class="ink">${frame.cpuTotal}%</b></span>
        <span>MEM <b class="ink">${Math.round(frame.ramUsed/frame.ramTotal*100)}%</b></span>
        <span>TEMP <b class="${frame.sensors[0].hot ? 'red' : 'ink'}">${frame.sensors[0].val}${frame.sensors[0].unit}</b></span>
      </div>
      <div class="grid-row row-top ${frame.gpus.length === 0 ? 'no-gpu' : ''}">
        ${renderCpuPanel(frame)}
        ${renderGpuPanel(frame)}
      </div>
      <div class="grid-row row-mid">
        ${renderMemoryPanel(frame)}
        ${renderDiskPanel(frame)}
        ${renderNetPanel(frame)}
      </div>
      <div class="grid-row row-bot">
        ${renderProcessPanel(frame)}
        ${renderThermalsPanel(frame)}
      </div>`;
  } else if (state.tab === 2) {
    state.focusedPanel = 'procs';
    vp.innerHTML = renderProcessPanel(frame, true);
  } else if (state.tab === 3) {
    const q = state.filter.trim().toLowerCase();
    const sensorRows = frame.sensors
      .filter(s => !q || s.cat.toLowerCase().includes(q) || s.name.toLowerCase().includes(q) || (q === 'hot' && s.hot))
      .map(s => `
        <tr>
          <td class="muted">${s.cat}</td>
          <td class="ink">${s.name}</td>
          <td class="num ${s.hot ? 'red' : s.warn ? 'amber' : 'ink'}">${s.val}${s.unit}</td>
          <td class="num muted">${s.max}${s.unit}</td>
          <td class="num ghost">${s.crit}${s.unit}</td>
          <td class="num">${s.hot ? '<span class="red">ALERT</span>' : '<span class="ok">OK</span>'}</td>
        </tr>`).join('');

    vp.innerHTML = `
      <div class="ws-hardware-grid">
        <div class="hw-cpu-span">${renderCpuPanel(frame)}</div>
        <section class="panel ${state.focusedPanel === 'thermals' ? 'focused' : ''}" data-panel="thermals">
          <div class="panel-head"><span class="panel-title">Full Sensor Matrix</span><span class="panel-meta">/ filter (nvme, fan, hot)</span></div>
          <div class="table-scroll">
            <table class="tui-table">
              <thead><tr><th>GROUP</th><th>SENSOR</th><th class="num">CURR</th><th class="num">MAX</th><th class="num">CRIT</th><th class="num">STATUS</th></tr></thead>
              <tbody>${sensorRows}</tbody>
            </table>
          </div>
        </section>
        ${frame.gpus.length ? renderGpuPanel(frame) : `
          <section class="panel">
            <div class="panel-head"><span class="panel-title">Topology &amp; Power</span><span class="panel-meta">Headless Server</span></div>
            <div class="panel-body">
              <div class="explain-card">
                <div class="bright">No Discrete GPU Detected</div>
                <div class="muted" style="margin-top:4px">Capability Probe disabled GPU polling threads and expanded the ${hw.threads}-thread NUMA matrix across 100% width.</div>
              </div>
              <div class="kv-grid" style="margin-top:6px">
                <span class="muted">NUMA Nodes</span><span class="ink">${hw.numaNodes}</span>
                <span class="muted">PSU Draw</span><span class="ink">412W (Dual Redundant)</span>
                <span class="muted">Governor</span><span class="ink">amd-pstate-epp (performance)</span>
              </div>
            </div>
          </section>`}
      </div>`;
  } else if (state.tab === 4) {
    const q = state.filter.trim().toLowerCase();
    const portRows = frame.procs
      .filter(p => p.port && (!q || p.port.includes(q) || p.app.toLowerCase().includes(q)))
      .map(p => `
        <tr class="${p.pid === state.selectedPid ? 'selected' : ''}" data-pid="${p.pid}">
          <td class="accent">${p.port}</td>
          <td class="ink">${p.app}</td>
          <td class="muted">${p.pid}</td>
          <td class="muted">${p.container || 'host'}</td>
          <td class="num"><button class="tui-chip danger port-kill-btn" data-pid="${p.pid}">[x] free</button></td>
        </tr>`).join('');

    const diskRows = frame.disks
      .filter(d => !q || d.dev.includes(q) || d.mount.includes(q))
      .map(d => `
        <tr>
          <td class="ink">${d.dev}</td>
          <td class="muted">${d.mount}</td>
          <td class="num">${fmtRate(d.readMB)}</td>
          <td class="num">${fmtRate(d.writeMB)}</td>
          <td class="num ${d.latMs > 15 ? 'red' : 'ok'}">${d.latMs}<span class="unit">ms</span></td>
          <td class="num muted">${d.smart}</td>
        </tr>`).join('');

    vp.innerHTML = `
      <div class="ws-two-col">
        <section class="panel ${state.focusedPanel === 'disk' ? 'focused' : ''}" data-panel="disk">
          <div class="panel-head"><span class="panel-title">Storage Devices &amp; Latency</span><span class="panel-meta">Live I/O + SMART</span></div>
          <div class="table-scroll">
            <table class="tui-table">
              <thead><tr><th>DEV</th><th>MOUNT</th><th class="num">READ</th><th class="num">WRITE</th><th class="num">LAT</th><th class="num">SMART</th></tr></thead>
              <tbody>${diskRows}</tbody>
            </table>
          </div>
        </section>
        <section class="panel ${state.focusedPanel === 'procs' ? 'focused' : ''}" data-panel="procs">
          <div class="panel-head"><span class="panel-title">Listening Ports &amp; Ownership</span><span class="panel-meta">Netlink SOCK_DIAG</span></div>
          <div class="table-scroll">
            <table class="tui-table">
              <thead><tr><th>PORT</th><th>PROCESS</th><th>PID</th><th>SCOPE</th><th class="num">ACTION</th></tr></thead>
              <tbody>${portRows}</tbody>
            </table>
          </div>
        </section>
      </div>`;
  }

  bindDynamicHandlers(frame);
}

function renderContextFooter() {
  const hintsEl = document.getElementById('context-hints');
  const map = {
    procs: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'select'],
      ['[/]', 'lens'],
      ['Enter', 'expand'],
      ['i', 'inspect'],
      ['x', 'signal'],
      ['/', 'filter'],
      ['?', 'help']
    ],
    cpu: [
      ['Tab/g', 'panel'],
      ['←→↑↓/hjkl', 'core'],
      ['[/]', 'view'],
      ['z', 'zoom'],
      ['e', 'explain'],
      ['/', 'filter'],
      ['?', 'help']
    ],
    mem: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'row'],
      ['z', 'zoom'],
      ['e', 'explain'],
      ['b', 'diff'],
      ['?', 'help']
    ],
    disk: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'mount'],
      [':all', 'show /boot'],
      ['z', 'zoom'],
      ['?', 'help']
    ],
    net: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'iface'],
      [':all', 'docker/down'],
      ['z', 'zoom'],
      ['?', 'help']
    ],
    gpu: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'adapter'],
      ['z', 'zoom'],
      ['e', 'explain'],
      ['?', 'help']
    ],
    thermals: [
      ['Tab/g', 'panel'],
      ['↑↓/jk', 'sensor'],
      ['3', 'all sensors'],
      ['e', 'explain'],
      ['?', 'help']
    ]
  };
  const items = map[state.focusedPanel] || map.procs;
  hintsEl.innerHTML = items.map(([k, desc]) => `<span><b class="key">${k}</b> ${desc}</span>`).join('');
}

function renderTopAndStatus(frame, diag) {
  const hw = HARDWARE_CAPABILITIES[state.hwKey];
  const topbar = document.getElementById('health-banner');
  topbar.className = `tui-topbar state-${diag.level}`;
  document.getElementById('host-info').textContent = hw.host;
  document.getElementById('health-status').textContent = diag.label;
  document.getElementById('health-detail').textContent = diag.level === 'nominal'
    ? `CPU ${frame.cpuTotal}%  MEM ${Math.round(frame.ramUsed/frame.ramTotal*100)}%` : '';

  document.getElementById('psi-inline').innerHTML =
    `<span class="muted">PSI</span> <span class="${frame.psiCpu > 15 ? 'amber' : 'ghost'}">C:${frame.psiCpu}%</span> <span class="${frame.psiMem > 15 ? 'red' : 'ghost'}">M:${frame.psiMem}%</span> <span class="${frame.psiIo > 15 ? 'red' : 'ghost'}">IO:${frame.psiIo}%</span>`;
  document.getElementById('clock-el').textContent = frame.ts.toTimeString().slice(0, 8);

  const caps = [`${hw.threads}T`, hw.numaNodes > 1 ? `${hw.numaNodes} NUMA` : null, hw.gpus.length ? `${hw.gpus.length} GPU` : 'HEADLESS', hw.hasBattery ? 'BAT' : 'AC'].filter(Boolean);
  document.getElementById('cap-badges').innerHTML = caps.map(c => `<span class="cap-tag">${c}</span>`).join('');

  const fp = document.getElementById('filter-pill');
  fp.classList.toggle('hidden', !state.filter);
  if (state.filter) fp.textContent = `FILTER: ${state.filter}`;

  document.getElementById('zoom-badge').classList.toggle('hidden', !state.zoomPanel);
  document.getElementById('baseline-badge').classList.toggle('hidden', !state.baseline);

  const triageBar = document.getElementById('triage-bar');
  if (diag.level !== 'nominal') {
    triageBar.classList.remove('hidden');
    triageBar.classList.toggle('warn', diag.level === 'amber');
    document.getElementById('triage-msg').textContent = `[!] ${diag.summary}`;
    document.getElementById('btn-focus-culprit').onclick = focusCulprit;
  } else {
    triageBar.classList.add('hidden');
  }

  const replayBadge = document.getElementById('replay-badge');
  const replayBar = document.getElementById('replay-bar');
  replayBadge.classList.toggle('hidden', !state.replayMode);
  replayBar.classList.toggle('hidden', !state.replayMode);
  if (state.replayMode) {
    const ago = 59 - state.replayIdx;
    replayBadge.textContent = `REPLAY -${ago}s`;
    document.getElementById('replay-time-label').textContent = ago === 0 ? 'LIVE (0s ago)' : `-${ago}s ago`;
    document.getElementById('replay-slider').value = state.replayIdx;
  }
}

function renderDrawer(frame, diag) {
  const drawer = document.getElementById('drawer');
  if (!state.drawerMode) { drawer.classList.add('hidden'); return; }
  drawer.classList.remove('hidden');
  const sel = frame.procs.find(p => p.pid === state.selectedPid) || frame.procs[0];
  const titleEl = document.getElementById('drawer-title');
  const bodyEl = document.getElementById('drawer-body');

  if (state.drawerMode === 'explain') {
    titleEl.textContent = 'EXPLAIN — Local Heuristic Engine (0ms · Offline)';
    bodyEl.innerHTML = `
      <div class="explain-card ${diag.level === 'red' ? 'red' : diag.level === 'amber' ? 'amber' : ''}">
        <div class="bright" style="font-weight:600">${diag.label}</div>
        <p style="margin-top:6px">${diag.reason}</p>
        <p style="margin-top:6px;color:var(--accent)">→ ${diag.action}</p>
      </div>
      <div class="explain-card">
        <div class="muted" style="font-size:11px;margin-bottom:5px">KERNEL PSI &amp; COLLECTOR BUDGET</div>
        <div class="kv-grid">
          <span class="muted">CPU / MEM / IO</span><span class="ink">${frame.psiCpu}% · ${frame.psiMem}% · ${frame.psiIo}%</span>
          <span class="muted">Engine Budget</span><span class="ok">0.3% CPU · 11.4M RSS (Zero fork/exec)</span>
        </div>
      </div>`;
  } else if (state.drawerMode === 'inspect' && sel) {
    titleEl.textContent = `INSPECT — ${sel.app} (PID ${sel.pid})`;
    bodyEl.innerHTML = `
      <div class="kv-grid">
        <span class="muted">Command</span><span class="ink" style="word-break:break-all">${sel.cmd}</span>
        <span class="muted">User / State</span><span class="ink">${sel.user} · ${sel.state}</span>
        <span class="muted">CPU / RAM</span><span class="ink">${sel.cpu}% · ${fmtMem(sel.memMB)}</span>
        <span class="muted">Open FDs</span><span class="${sel.fdLimit && sel.fds/sel.fdLimit > 0.75 ? 'amber' : 'ink'}">${sel.fds} / ${sel.fdLimit || '∞'}</span>
        <span class="muted">Listening Port</span><span class="accent">${sel.port || 'none'}</span>
        <span class="muted">cgroup v2</span><span class="ink">${sel.container ? `${sel.container} (${sel.cgroupMemLimitMB}M limit)` : 'host slice'}</span>
      </div>
      <div style="display:flex;gap:8px;margin-top:8px">
        <button class="tui-chip" id="drawer-pause">${state.pausedPids.has(sel.pid) ? 'Resume (SIGCONT)' : 'Freeze (SIGSTOP)'}</button>
        <button class="tui-chip danger" id="drawer-kill">Terminate (SIGTERM)</button>
      </div>`;
    document.getElementById('drawer-pause').onclick = () => togglePauseProc(sel);
    document.getElementById('drawer-kill').onclick = () => openKillModal(sel);
  }
}

/* ---------- Actions & Modals ---------- */
function focusCulprit() {
  const diag = diagnose(currentFrame());
  if (!diag.culpritPid) return;
  state.tab = 1;
  state.focusedPanel = 'procs';
  state.selectedPid = diag.culpritPid;
  state.orderLocked = true;
  render();
  toast(`Focused culprit PID ${diag.culpritPid} (Order locked)`);
}

function togglePauseProc(proc) {
  if (state.pausedPids.has(proc.pid)) { state.pausedPids.delete(proc.pid); toast(`Sent SIGCONT to ${proc.app}`); }
  else { state.pausedPids.add(proc.pid); toast(`Frozen ${proc.app} via SIGSTOP`); }
  pushTick();
}

function openKillModal(proc) {
  if (!proc) return;
  const bd = document.getElementById('modal-backdrop');
  bd.classList.remove('hidden');
  document.getElementById('modal-title').textContent = `Safe Signal Control — ${proc.app} (PID ${proc.pid})`;
  document.getElementById('modal-body').innerHTML = `
    <p>Target: <b class="bright">${proc.app}</b> (PID ${proc.pid}${proc.port ? `, port <span class="accent">${proc.port}</span>` : ''})</p>
    <p class="muted" style="margin-top:6px;font-size:11.5px">${proc.cmd}</p>`;
  document.getElementById('modal-actions').innerHTML = `
    <button class="tui-chip" id="m-cancel">Cancel [Esc]</button>
    <button class="tui-chip" id="m-freeze">${state.pausedPids.has(proc.pid) ? 'Resume (SIGCONT)' : 'Freeze (SIGSTOP)'}</button>
    <button class="tui-chip danger" id="m-term">Send SIGTERM</button>`;
  const close = () => bd.classList.add('hidden');
  document.getElementById('m-cancel').onclick = close;
  document.getElementById('m-freeze').onclick = () => { close(); togglePauseProc(proc); };
  document.getElementById('m-term').onclick = () => {
    close(); state.killedPids.add(proc.pid); if (state.drawerMode === 'inspect') state.drawerMode = null;
    toast(`Sent SIGTERM to ${proc.app} (PID ${proc.pid})`); pushTick();
  };
}

const COMMANDS = [
  { id: 'theme', label: 'Cycle Theme (Dark Cockpit / Light / TTY-16)', hint: 't', run: () => cycleTheme() },
  { id: 'diff', label: 'Toggle Baseline / Diff Mode', hint: 'b', run: () => toggleBaseline() },
  { id: 'replay', label: 'Toggle Time-Travel Spike Replay', hint: 'p', run: () => toggleReplay() },
  { id: 'explain', label: 'Open Local Explain Drawer', hint: 'e', run: () => { state.drawerMode = 'explain'; render(); } },
  { id: 'kill3000', label: 'Free listening port :3000 (nextrush-api)', hint: ':3000', run: () => {
    const p = currentFrame().procs.find(x => x.port === ':3000');
    if (p) openKillModal(p); else toast('No process listening on :3000');
  }},
  { id: 'kernel', label: 'Toggle Kernel Threads (kworker)', hint: ':kernel', run: () => { state.showKernel = !state.showKernel; render(); toast(`Kernel threads: ${state.showKernel ? 'shown' : 'hidden'}`); } },
  { id: 'all', label: 'Toggle Hidden Docker/System Mounts & Ifaces', hint: ':all', run: () => { state.showHiddenNetDisk = !state.showHiddenNetDisk; render(); toast(`Hidden mounts/ifaces: ${state.showHiddenNetDisk ? 'shown' : 'hidden'}`); } },
  { id: 'export', label: 'Export Incident Snapshot (JSON)', hint: 'Ctrl+S', run: () => exportSnapshot() },
  { id: 'reset', label: 'Restore Killed / Paused Demo Processes', hint: ':reset', run: () => { state.killedPids.clear(); state.pausedPids.clear(); pushTick(); toast('Restored demo processes'); } }
];

function cycleTheme() {
  const order = ['dark', 'light', 'ansi'];
  const cur = document.documentElement.dataset.theme || 'dark';
  const next = order[(order.indexOf(cur) + 1) % order.length];
  document.documentElement.dataset.theme = next;
  document.querySelectorAll('[data-theme-btn]').forEach(b => b.classList.toggle('active', b.dataset.themeBtn === next));
  toast(`Theme: ${next.toUpperCase()}`);
}

function openPalette() {
  state.paletteOpen = true;
  document.getElementById('palette-backdrop').classList.remove('hidden');
  const inp = document.getElementById('palette-input');
  inp.value = '';
  renderPalette();
  setTimeout(() => inp.focus(), 10);
}

function closePalette() {
  state.paletteOpen = false;
  document.getElementById('palette-backdrop').classList.add('hidden');
}

function renderPalette() {
  const q = document.getElementById('palette-input').value.trim().toLowerCase();
  const filtered = COMMANDS.filter(c => c.label.toLowerCase().includes(q) || c.hint.toLowerCase().includes(q));
  const ul = document.getElementById('palette-list');
  ul.innerHTML = filtered.map((c, i) => `<li class="palette-item ${i === 0 ? 'active' : ''}" data-cmd="${c.id}"><span>${c.label}</span><span class="muted">${c.hint}</span></li>`).join('');
  ul.querySelectorAll('.palette-item').forEach(li => {
    li.onclick = () => { const cmd = COMMANDS.find(c => c.id === li.dataset.cmd); closePalette(); cmd?.run(); };
  });
}

function openFilterPrompt() {
  state.filterPromptOpen = true;
  const bar = document.getElementById('universal-filter-bar');
  const inp = document.getElementById('universal-filter-input');
  bar.classList.remove('hidden');
  inp.value = state.filter;
  setTimeout(() => inp.focus(), 10);
}

function closeFilterPrompt(clearValue = false) {
  state.filterPromptOpen = false;
  document.getElementById('universal-filter-bar').classList.add('hidden');
  if (clearValue) state.filter = '';
  render();
}

function exportSnapshot() {
  const f = currentFrame();
  const blob = new Blob([JSON.stringify({ tool: 'triage-snapshot', ts: f.ts.toISOString(), diagnosis: diagnose(f), psi: { cpu: f.psiCpu, mem: f.psiMem, io: f.psiIo } }, null, 2)], { type: 'application/json' });
  const a = document.createElement('a'); a.href = URL.createObjectURL(blob); a.download = `triage-snapshot-${Date.now()}.json`; a.click();
  toast('Exported incident snapshot JSON');
}

function toggleBaseline() { state.baseline = state.baseline ? null : currentFrame(); toast(state.baseline ? 'Baseline locked (showing Δ)' : 'Baseline cleared'); render(); }
function toggleReplay() { state.replayMode = !state.replayMode; state.replayIdx = state.replayMode ? 37 : 59; render(); }

let toastTimer;
function toast(msg) {
  const el = document.getElementById('toast');
  el.textContent = msg; el.classList.remove('hidden');
  clearTimeout(toastTimer); toastTimer = setTimeout(() => el.classList.add('hidden'), 2400);
}

/* ---------- Dynamic Event Binding ---------- */
function bindDynamicHandlers(frame) {
  document.querySelectorAll('[data-panel]').forEach(sec => {
    sec.onclick = () => {
      if (state.focusedPanel !== sec.dataset.panel) {
        state.focusedPanel = sec.dataset.panel;
        render();
      }
    };
  });

  document.querySelectorAll('[data-lens]').forEach(el => {
    el.onclick = (e) => { e.stopPropagation(); state.focusedPanel = 'procs'; state.lens = el.dataset.lens; render(); };
  });

  document.querySelectorAll('[data-cpuview]').forEach(el => {
    el.onclick = (e) => { e.stopPropagation(); state.focusedPanel = 'cpu'; state.cpuView = el.dataset.cpuview; render(); };
  });

  document.querySelectorAll('[data-core]').forEach(el => {
    el.onclick = (e) => { e.stopPropagation(); state.focusedPanel = 'cpu'; state.selectedCore = Number(el.dataset.core); render(); };
  });

  document.querySelectorAll('table.tui-table tbody tr[data-pid]').forEach(tr => {
    tr.onclick = (e) => {
      e.stopPropagation();
      const pid = Number(tr.dataset.pid);
      state.focusedPanel = 'procs';
      if (state.selectedPid === pid && state.lens === 'apps') {
        if (state.expandedPids.has(pid)) state.expandedPids.delete(pid);
        else state.expandedPids.add(pid);
      }
      state.selectedPid = pid;
      state.orderLocked = true;
      render();
    };
    tr.ondblclick = (e) => {
      e.stopPropagation();
      state.selectedPid = Number(tr.dataset.pid);
      state.drawerMode = 'inspect';
      render();
    };
  });

  document.querySelectorAll('.port-kill-btn').forEach(btn => {
    btn.onclick = (e) => { e.stopPropagation(); const p = frame.procs.find(x => x.pid === Number(btn.dataset.pid)); openKillModal(p); };
  });
}

function applyBreakpoint() {
  const term = document.getElementById('terminal');
  term.classList.remove('bp-xl', 'bp-md', 'bp-sm', 'bp-xs');
  let bp = state.bpMode;
  if (bp === 'auto') { const w = window.innerWidth; bp = w >= 1280 ? 'xl' : w >= 920 ? 'md' : w >= 660 ? 'sm' : 'xs'; }
  term.classList.add(`bp-${bp}`);
  const colsMap = { xl: '168×44', md: '124×38', sm: '92×34', xs: '64×28' };
  document.getElementById('chrome-meta').textContent = `${colsMap[bp]} · ${bp.toUpperCase()} · DEC-2026 sync`;
}

function render() {
  applyBreakpoint();
  const frame = currentFrame();
  const diag = diagnose(frame);
  renderTopAndStatus(frame, diag);
  renderWorkspace(frame);
  renderDrawer(frame, diag);
  renderContextFooter();
  document.getElementById('go-jump-bar').classList.toggle('hidden', !state.goJumpPending);
  document.querySelectorAll('.tab').forEach(t => t.classList.toggle('active', Number(t.dataset.tab) === state.tab));
}

function pushTick() {
  if (!state.replayMode) {
    state.tick++;
    state.history.push(generateFrame(0));
    if (state.history.length > 60) state.history.shift();
  }
  render();
}

/* ---------- Unified Zero-Conflict Keyboard Router ---------- */
window.addEventListener('keydown', (e) => {
  const frame = currentFrame();
  const hw = HARDWARE_CAPABILITIES[state.hwKey];

  // 1. Filter Prompt Mode
  if (state.filterPromptOpen) {
    if (e.key === 'Enter') { e.preventDefault(); closeFilterPrompt(false); }
    else if (e.key === 'Escape') { e.preventDefault(); closeFilterPrompt(true); }
    return;
  }

  // 2. Command Palette Mode
  if (state.paletteOpen) {
    if (e.key === 'Escape') { e.preventDefault(); closePalette(); }
    else if (e.key === 'Enter') { e.preventDefault(); document.querySelector('.palette-item.active')?.click(); }
    return;
  }

  // 3. Help / Confirm Modal / Drawer Escape Chain
  if (e.key === 'Escape') {
    e.preventDefault();
    if (state.goJumpPending) { state.goJumpPending = false; render(); return; }
    if (state.helpOpen) { state.helpOpen = false; document.getElementById('help-backdrop').classList.add('hidden'); return; }
    if (!document.getElementById('modal-backdrop').classList.contains('hidden')) { document.getElementById('modal-backdrop').classList.add('hidden'); return; }
    if (state.drawerMode) { state.drawerMode = null; render(); return; }
    if (state.filter) { state.filter = ''; render(); toast('Filter cleared'); return; }
    if (state.orderLocked) { state.orderLocked = false; render(); toast('Live sort resumed'); return; }
    if (state.zoomPanel) { state.zoomPanel = null; render(); return; }
    return;
  }

  // 4. Go-Jump Prefix ('g' + target)
  if (state.goJumpPending) {
    e.preventDefault();
    state.goJumpPending = false;
    const jumpMap = { c: 'cpu', u: 'gpu', m: 'mem', s: 'disk', n: 'net', p: 'procs', t: 'thermals', g: 'cpu' };
    const target = jumpMap[e.key.toLowerCase()];
    if (target && availablePanels(frame).includes(target)) {
      state.tab = 1;
      state.zoomPanel = null;
      state.focusedPanel = target;
    }
    render();
    return;
  }

  // Global Shortcuts (Ctrl+F, Ctrl+P, Ctrl+S)
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') { e.preventDefault(); openFilterPrompt(); return; }
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'p') { e.preventDefault(); openPalette(); return; }
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); exportSnapshot(); return; }

  // Workspace Switch (1-4)
  if (['1', '2', '3', '4'].includes(e.key)) {
    state.tab = Number(e.key);
    state.zoomPanel = null;
    render();
    return;
  }

  // Panel Focus Cycle (Tab / Shift+Tab)
  if (e.key === 'Tab') {
    e.preventDefault();
    const panels = availablePanels(frame);
    const idx = panels.indexOf(state.focusedPanel);
    const nextIdx = e.shiftKey ? (idx - 1 + panels.length) % panels.length : (idx + 1) % panels.length;
    state.focusedPanel = panels[nextIdx];
    render();
    return;
  }

  // Vim Go-Jump Trigger ('g')
  if (e.key === 'g') {
    state.goJumpPending = true;
    render();
    return;
  }

  // Universal Filter ('/') & Command Palette (':')
  if (e.key === '/') { e.preventDefault(); openFilterPrompt(); return; }
  if (e.key === ':') { e.preventDefault(); openPalette(); return; }
  if (e.key === '?') { state.helpOpen = !state.helpOpen; document.getElementById('help-backdrop').classList.toggle('hidden', !state.helpOpen); return; }

  // Panel Lens / CPU View Cycle ('[' and ']') — also scrubs replay when replayMode is active
  if (e.key === '[' || e.key === ']') {
    const dir = e.key === ']' ? 1 : -1;
    if (state.replayMode) {
      state.replayIdx = Math.max(0, Math.min(59, state.replayIdx + dir * 2));
      render();
      return;
    }
    if (state.focusedPanel === 'procs') {
      const lenses = ['apps', 'containers', 'ports', 'tree'];
      state.lens = lenses[(lenses.indexOf(state.lens) + dir + lenses.length) % lenses.length];
      render();
    } else if (state.focusedPanel === 'cpu' && hw.threads > 16) {
      const views = ['heatmap', 'grid', 'table'];
      state.cpuView = views[(views.indexOf(state.cpuView) + dir + views.length) % views.length];
      render();
    }
    return;
  }

  // Zoom Focused Panel ('z' or 'Enter' on non-process panels)
  if (e.key === 'z') {
    state.zoomPanel = state.zoomPanel ? null : state.focusedPanel;
    render();
    return;
  }

  // Context-Aware Sacred Movement (Arrows + hjkl)
  const isDown = e.key === 'ArrowDown' || e.key === 'j';
  const isUp = e.key === 'ArrowUp' || e.key === 'k';
  const isLeft = e.key === 'ArrowLeft' || e.key === 'h';
  const isRight = e.key === 'ArrowRight' || e.key === 'l';

  if (isDown || isUp || isLeft || isRight) {
    e.preventDefault();
    if (state.focusedPanel === 'cpu') {
      const step = isRight ? 1 : isLeft ? -1 : isDown ? 8 : -8;
      state.selectedCore = (state.selectedCore + step + hw.threads) % hw.threads;
      render();
    } else if (state.focusedPanel === 'procs') {
      if (isLeft) { state.expandedPids.delete(state.selectedPid); render(); return; }
      if (isRight) { state.expandedPids.add(state.selectedPid); render(); return; }
      const list = getFilteredProcs(frame);
      if (!list.length) return;
      const idx = list.findIndex(p => p.pid === state.selectedPid);
      const next = isDown ? (idx + 1) % list.length : (idx - 1 + list.length) % list.length;
      state.selectedPid = list[next].pid;
      state.orderLocked = true;
      render();
    } else {
      const p = state.focusedPanel;
      const delta = (isDown || isRight) ? 1 : -1;
      state.subCursor[p] = Math.max(0, (state.subCursor[p] || 0) + delta);
      render();
    }
    return;
  }

  if (e.key === 'Enter') {
    e.preventDefault();
    if (state.focusedPanel === 'procs') {
      const sel = frame.procs.find(p => p.pid === state.selectedPid);
      if (sel && sel.children.length > 0 && state.lens === 'apps') {
        if (state.expandedPids.has(sel.pid)) state.expandedPids.delete(sel.pid);
        else state.expandedPids.add(sel.pid);
      } else {
        state.drawerMode = 'inspect';
      }
    } else {
      state.zoomPanel = state.zoomPanel ? null : state.focusedPanel;
    }
    render();
    return;
  }

  // Diagnostic & Quick Actions
  if (e.key === 'e') { state.drawerMode = state.drawerMode === 'explain' ? null : 'explain'; render(); }
  else if (e.key === 'i') { state.drawerMode = state.drawerMode === 'inspect' ? null : 'inspect'; render(); }
  else if (e.key === 'f') { focusCulprit(); }
  else if (e.key === 'p') { toggleReplay(); }
  else if (e.key === 'b') { toggleBaseline(); }
  else if (e.key === 't') { cycleTheme(); }
  else if (e.key === 'x') { openKillModal(frame.procs.find(p => p.pid === state.selectedPid)); }
});

/* ---------- Wire External Controls ---------- */
document.querySelectorAll('[data-hw]').forEach(btn => {
  btn.onclick = () => {
    document.querySelectorAll('[data-hw]').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.hwKey = btn.dataset.hw;
    state.baseline = null;
    if (state.hwKey === 'server' && state.focusedPanel === 'gpu') state.focusedPanel = 'cpu';
    seedHistory();
    render();
  };
});

document.querySelectorAll('[data-scenario]').forEach(btn => {
  btn.onclick = () => {
    document.querySelectorAll('[data-scenario]').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.scenario = btn.dataset.scenario;
    state.replayMode = false;
    pushTick();
  };
});

document.querySelectorAll('[data-bp]').forEach(btn => {
  btn.onclick = () => {
    document.querySelectorAll('[data-bp]').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.bpMode = btn.dataset.bp;
    render();
  };
});

document.querySelectorAll('[data-theme-btn]').forEach(btn => {
  btn.onclick = () => {
    document.querySelectorAll('[data-theme-btn]').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    document.documentElement.dataset.theme = btn.dataset.themeBtn;
  };
});

document.querySelectorAll('.tab').forEach(t => { t.onclick = () => { state.tab = Number(t.dataset.tab); state.zoomPanel = null; render(); }; });
document.getElementById('btn-close-drawer').onclick = () => { state.drawerMode = null; render(); };
document.getElementById('btn-explain-alert').onclick = () => { state.drawerMode = 'explain'; render(); };
document.getElementById('btn-resume-live').onclick = () => { state.replayMode = false; render(); };
document.getElementById('btn-close-help').onclick = () => { state.helpOpen = false; document.getElementById('help-backdrop').classList.add('hidden'); };
document.getElementById('replay-slider').oninput = (e) => { state.replayIdx = Number(e.target.value); render(); };
document.getElementById('universal-filter-input').oninput = (e) => { state.filter = e.target.value; render(); };
document.getElementById('palette-input').oninput = () => renderPalette();
document.getElementById('palette-backdrop').onclick = (e) => { if (e.target.id === 'palette-backdrop') closePalette(); };
window.addEventListener('resize', () => { if (state.bpMode === 'auto') applyBreakpoint(); });

seedHistory();
render();
setInterval(pushTick, 1200);
