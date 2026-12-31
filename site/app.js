// Dracua 3D Interactive Desktop Playground & Contract Explorer
// Zero external dependencies; strict obsidian/ivory/crimson palette lock (#0A0A0C, #171418, #F4E9D4, #D40828, #E0263F).

const PALETTE = {
  obsidian: '#0A0A0C',
  surface: '#171418',
  panel: '#121015',
  ivory: '#F4E9D4',
  ivorySoft: 'rgba(244, 233, 212, 0.78)',
  ivoryMid: 'rgba(244, 233, 212, 0.5)',
  ivoryLine: 'rgba(244, 233, 212, 0.22)',
  ivoryFaint: 'rgba(244, 233, 212, 0.08)',
  crimson: '#D40828',
  crimsonLit: '#E0263F',
  crimsonSoft: 'rgba(212, 8, 40, 0.22)',
  crimsonGlow: 'rgba(224, 38, 63, 0.42)',
};

const SCENARIO_META = {
  confirmed: {
    buttonKey: 'confirmed',
    targetId: 'native',
    banner: 'Rung 1 · AXPress threaded behind your untouched Front User Window -> confirmed (exit 0)',
    badge: 'AX_DIFF · CONFIRMED',
  },
  rung2_confirmed: {
    buttonKey: 'rung2_confirmed',
    targetId: 'native',
    banner: 'Rung 2 · SkyLight per-PID event arced to Native App (AppKit) -> confirmed (exit 0)',
    badge: 'PID_EVENT · CONFIRMED',
  },
  unverifiable: {
    buttonKey: 'rung2_confirmed',
    targetId: 'cdp',
    banner: 'Rung 2 · Per-PID event hit Electron echo-risk surface without independent readback -> unverifiable (exit 4)',
    badge: 'ELECTRON · UNVERIFIABLE',
  },
  suspected_noop: {
    buttonKey: 'rung2_confirmed',
    targetId: 'cdp',
    banner: 'Rung 2 · Per-PID event on Chromium web content showed 0 diff across 2 samples -> suspected_noop (exit 5)',
    badge: 'CHROMIUM · 2 SAMPLES NO-OP',
  },
  rung3_cdp: {
    buttonKey: 'rung3_cdp',
    targetId: 'cdp',
    banner: 'Rung 3 · Isolated Chrome CDP DOM/ARIA pulse masked secret input as [redacted] -> confirmed (exit 0)',
    badge: 'DOM_DIFF · [REDACTED]',
  },
  refused: {
    buttonKey: 'rung4_strike',
    targetId: 'user_shield',
    banner: 'Rung 4 · Strike rebounded off crimson background_only shield -> refused (background_only_violation, exit 2)',
    badge: 'SHIELD HELD · REFUSED',
  },
  rung4_granted: {
    buttonKey: 'rung4_strike',
    targetId: 'canvas',
    banner: 'Rung 4 · Opt-in session (background_only: false) spent its 1-shot grant on Opaque Canvas -> unverifiable (exit 4, restored_frontmost: false)',
    badge: '1-SHOT SPENT · UNVERIFIABLE',
  },
  rung4_grant_consumed: {
    buttonKey: 'rung4_strike',
    targetId: 'user_shield',
    banner: 'Rung 4 · Reused spent grant in opted-in session -> refused (foreground_grant_consumed, exit 2)',
    badge: 'GRANT CONSUMED · REFUSED',
  },
  partial: {
    buttonKey: 'partial',
    targetId: 'native',
    banner: 'Batch · Step 0 confirmed, then window bounds moved (window_changed) -> halted cleanly as partial (exit 3)',
    badge: 'WINDOW_CHANGED · PARTIAL',
  },
  user_interference: {
    buttonKey: 'user_interference',
    targetId: 'user',
    banner: 'The user always wins · Human input nudged Front User Window -> aborted mid-flight as refused (user_interference, exit 2)',
    badge: 'USER WON · ABORTED',
  },
};

const reducedMotionQuery = window.matchMedia('(prefers-reduced-motion: reduce)');

const appState = {
  fixtures: null,
  fixturesState: 'loading',
  fixturesError: '',
  activeKey: null,
  rung2Mode: 'rung2_confirmed',
  optInSession: false,
  grantState: 'none',
  userEvents: 0,
  reducedMotion: reducedMotionQuery.matches,
  camera: {
    yaw: -0.22,
    pitch: 0.1,
    targetYaw: -0.22,
    targetPitch: 0.1,
    parallaxYaw: 0,
    parallaxPitch: 0,
    dragging: false,
    dragStartX: 0,
    dragStartY: 0,
    hoverUserWindow: false,
  },
  anim: {
    time: 0,
    pulseStart: -1.1,
    pulseDuration: 1.45,
    pulseScenario: null,
    shieldRipple: 0,
    shieldCloseFlash: 0,
    userNudge: 0,
    nativeShift: 0,
    shards: [],
  },
  projectedUserQuad: null,
};

// 4 layered 3D obsidian glass windows fanned cleanly across the wide viewport in true Z depth:
// Z = +120 Front User Window ("Your Active Work")
// Z = 0    Background Native App (TextEdit)
// Z = -90  Isolated Chrome CDP Tab
// Z = -160 Opaque GPU Canvas
const LAYERS = [
  {
    id: 'canvas',
    title: 'GPU CANVAS',
    zLabel: 'Z -160',
    x: 382,
    y: 22,
    z: -160,
    w: 204,
    h: 130,
  },
  {
    id: 'cdp',
    title: 'CHROME CDP',
    zLabel: 'Z -90',
    x: 238,
    y: -38,
    z: -90,
    w: 220,
    h: 138,
  },
  {
    id: 'native',
    title: 'TEXTEDIT (BG)',
    zLabel: 'Z 0',
    x: 82,
    y: -4,
    z: 0,
    w: 226,
    h: 144,
  },
  {
    id: 'user',
    title: 'YOUR ACTIVE WORK',
    zLabel: 'Z +120',
    x: -166,
    y: 12,
    z: 120,
    w: 220,
    h: 142,
  },
];

const EMITTER_3D = { x: -405, y: 12, z: -10 };

function clamp(v, min, max) {
  return Math.max(min, Math.min(max, v));
}

function lerp(a, b, t) {
  return a + (b - a) * t;
}

function easeOutCubic(t) {
  const k = clamp(t, 0, 1);
  return 1 - (1 - k) ** 3;
}

function rotate3D(p, yaw, pitch) {
  const cy = Math.cos(yaw);
  const sy = Math.sin(yaw);
  const x1 = p.x * cy - p.z * sy;
  const z1 = p.x * sy + p.z * cy;

  const cp = Math.cos(pitch);
  const sp = Math.sin(pitch);
  const y2 = p.y * cp - z1 * sp;
  const z2 = p.y * sp + z1 * cp;
  return { x: x1, y: y2, z: z2 };
}

function project3D(p, cam, width, height) {
  const r = rotate3D(p, cam.yaw + cam.parallaxYaw, cam.pitch + cam.parallaxPitch);
  // Responsive focal scaling so all 4 depth layers + emitter fit crisply on both 1280px desktop and 390px mobile.
  const fitScale = Math.min(width / 960, height / 330);
  const focal = 740 * clamp(fitScale, 0.42, 1.06);
  const cameraDist = 800;
  const depth = cameraDist - r.z;
  const scale = focal / Math.max(220, depth);
  const cx = width * 0.51;
  const cy = height * 0.48;
  return {
    x: cx + r.x * scale,
    y: cy + r.y * scale,
    z: r.z,
    scale,
  };
}

function cubicBezier3D(p0, p1, p2, p3, t) {
  const u = 1 - t;
  const tt = t * t;
  const uu = u * u;
  const uuu = uu * u;
  const ttt = tt * t;
  return {
    x: uuu * p0.x + 3 * uu * t * p1.x + 3 * u * tt * p2.x + ttt * p3.x,
    y: uuu * p0.y + 3 * uu * t * p1.y + 3 * u * tt * p2.y + ttt * p3.y,
    z: uuu * p0.z + 3 * uu * t * p1.z + 3 * u * tt * p2.z + ttt * p3.z,
  };
}

function pointInQuad(px, py, quad) {
  if (!quad || quad.length !== 4) return false;
  let pos = 0;
  let neg = 0;
  for (let i = 0; i < 4; i += 1) {
    const a = quad[i];
    const b = quad[(i + 1) % 4];
    const cross = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
    if (cross > 0) pos += 1;
    else if (cross < 0) neg += 1;
  }
  return pos === 0 || neg === 0;
}

function getLayerPosition(layer, time) {
  const breathe = appState.reducedMotion ? 0 : Math.sin(time * 1.15 + layer.z * 0.02) * 2.8;
  let dx = 0;
  let dy = breathe;
  let dz = 0;

  if (layer.id === 'native' && appState.anim.nativeShift > 0.001) {
    dx += appState.anim.nativeShift * 36;
    dy -= appState.anim.nativeShift * 20;
  }
  if (layer.id === 'user' && appState.anim.userNudge > 0.001) {
    const n = appState.anim.userNudge;
    dx -= Math.sin(n * Math.PI) * 24;
    dy -= Math.sin(n * Math.PI) * 14;
    dz += Math.sin(n * Math.PI) * 22;
  }
  return { x: layer.x + dx, y: layer.y + dy, z: layer.z + dz };
}

function drawRoundedRectPath(ctx, x, y, w, h, r) {
  const rr = Math.min(r, w / 2, h / 2);
  ctx.beginPath();
  ctx.moveTo(x + rr, y);
  ctx.lineTo(x + w - rr, y);
  ctx.quadraticCurveTo(x + w, y, x + w, y + rr);
  ctx.lineTo(x + w, y + h - rr);
  ctx.quadraticCurveTo(x + w, y + h, x + w - rr, y + h);
  ctx.lineTo(x + rr, y + h);
  ctx.quadraticCurveTo(x, y + h, x, y + h - rr);
  ctx.lineTo(x, y + rr);
  ctx.quadraticCurveTo(x, y, x + rr, y);
  ctx.closePath();
}

function drawCornerReticles(ctx, w, h, cam) {
  const pad = 12;
  const arm = 16;
  ctx.save();
  ctx.strokeStyle = 'rgba(212, 8, 40, 0.55)';
  ctx.lineWidth = 1.25;

  const corners = [
    [pad, pad, 1, 1],
    [w - pad, pad, -1, 1],
    [pad, h - pad, 1, -1],
    [w - pad, h - pad, -1, -1],
  ];
  for (const [cx, cy, sx, sy] of corners) {
    ctx.beginPath();
    ctx.moveTo(cx + sx * arm, cy);
    ctx.lineTo(cx, cy);
    ctx.lineTo(cx, cy + sy * arm);
    ctx.stroke();

    ctx.fillStyle = PALETTE.crimson;
    ctx.beginPath();
    ctx.moveTo(cx + sx * 4, cy + sy * 4);
    ctx.lineTo(cx + sx * 8.5, cy + sy * 4);
    ctx.lineTo(cx + sx * 4, cy + sy * 8.5);
    ctx.closePath();
    ctx.fill();
  }

  const yawDeg = Math.round(((cam.yaw + cam.parallaxYaw) * 180) / Math.PI);
  const pitchDeg = Math.round(((cam.pitch + cam.parallaxPitch) * 180) / Math.PI);
  ctx.font = '600 9.5px ui-monospace, "SFMono-Regular", Menlo, monospace';
  ctx.fillStyle = 'rgba(244, 233, 212, 0.48)';
  ctx.textAlign = 'right';
  const hudText = w < 520 ? `YAW ${yawDeg}DEG · 4 LAYERS` : `YAW ${yawDeg}DEG · PITCH ${pitchDeg}DEG · 4 DEPTH LAYERS`;
  ctx.fillText(hudText, w - 24, 24);
  ctx.restore();
}

function drawPerspectiveGrid(ctx, cam, w, h) {
  ctx.save();
  const floorY = 136;
  const xLines = [-460, -345, -230, -115, 0, 115, 230, 345, 460];
  const zLines = [-220, -140, -60, 20, 100, 180];

  for (const gx of xLines) {
    const p1 = project3D({ x: gx, y: floorY, z: -220 }, cam, w, h);
    const p2 = project3D({ x: gx, y: floorY, z: 180 }, cam, w, h);
    ctx.beginPath();
    ctx.moveTo(p1.x, p1.y);
    ctx.lineTo(p2.x, p2.y);
    ctx.strokeStyle = gx === 0 ? 'rgba(212, 8, 40, 0.22)' : 'rgba(244, 233, 212, 0.05)';
    ctx.lineWidth = 1;
    ctx.stroke();
  }

  for (const gz of zLines) {
    const p1 = project3D({ x: -460, y: floorY, z: gz }, cam, w, h);
    const p2 = project3D({ x: 460, y: floorY, z: gz }, cam, w, h);
    ctx.beginPath();
    ctx.moveTo(p1.x, p1.y);
    ctx.lineTo(p2.x, p2.y);
    ctx.strokeStyle = gz === 100 ? 'rgba(212, 8, 40, 0.2)' : 'rgba(244, 233, 212, 0.05)';
    ctx.lineWidth = 1;
    ctx.stroke();
  }
  ctx.restore();
}

function drawEmitter(ctx, cam, w, h, time) {
  const pt = project3D(EMITTER_3D, cam, w, h);
  const pulse = appState.reducedMotion ? 1 : 0.88 + Math.sin(time * 2.4) * 0.12;
  const r = Math.max(10, 17 * pt.scale);

  ctx.save();
  const grad = ctx.createRadialGradient(pt.x, pt.y, 1, pt.x, pt.y, r * 3.2);
  grad.addColorStop(0, 'rgba(224, 38, 63, 0.48)');
  grad.addColorStop(0.5, 'rgba(212, 8, 40, 0.14)');
  grad.addColorStop(1, 'rgba(10, 10, 12, 0)');
  ctx.fillStyle = grad;
  ctx.beginPath();
  ctx.arc(pt.x, pt.y, r * 3.2, 0, Math.PI * 2);
  ctx.fill();

  ctx.beginPath();
  ctx.moveTo(pt.x, pt.y - r * 1.15);
  ctx.lineTo(pt.x + r * 1.15, pt.y);
  ctx.lineTo(pt.x, pt.y + r * 1.15);
  ctx.lineTo(pt.x - r * 1.15, pt.y);
  ctx.closePath();
  ctx.fillStyle = PALETTE.surface;
  ctx.fill();
  ctx.strokeStyle = PALETTE.crimsonLit;
  ctx.lineWidth = 1.6;
  ctx.stroke();

  // Inner fang core
  ctx.beginPath();
  ctx.moveTo(pt.x - r * 0.44, pt.y - r * 0.34);
  ctx.lineTo(pt.x - r * 0.17, pt.y + r * 0.44);
  ctx.lineTo(pt.x, pt.y - r * 0.08);
  ctx.lineTo(pt.x + r * 0.17, pt.y + r * 0.44);
  ctx.lineTo(pt.x + r * 0.44, pt.y - r * 0.34);
  ctx.strokeStyle = PALETTE.ivory;
  ctx.lineWidth = 1.6 * pulse;
  ctx.stroke();

  if (w >= 440) {
    ctx.font = '700 9.5px ui-monospace, "SFMono-Regular", Menlo, monospace';
    ctx.fillStyle = PALETTE.ivorySoft;
    ctx.textAlign = 'center';
    ctx.fillText('DRACUA DAEMON', pt.x, pt.y + r * 2.15);
    ctx.fillStyle = PALETTE.crimsonLit;
    ctx.fillText('UNIX 0600', pt.x, pt.y + r * 2.95);
  }
  ctx.restore();
}

function drawWindowCard(ctx, layer, cam, w, h, dpr, time, pulseT) {
  const pos = getLayerPosition(layer, time);
  const hw = layer.w / 2;
  const hh = layer.h / 2;

  // Dashed ghost outline when Native App moves during Partial batch
  if (layer.id === 'native' && appState.anim.nativeShift > 0.08) {
    const gTL = project3D({ x: layer.x - hw, y: layer.y - hh, z: layer.z }, cam, w, h);
    const gTR = project3D({ x: layer.x + hw, y: layer.y - hh, z: layer.z }, cam, w, h);
    const gBR = project3D({ x: layer.x + hw, y: layer.y + hh, z: layer.z }, cam, w, h);
    const gBL = project3D({ x: layer.x - hw, y: layer.y + hh, z: layer.z }, cam, w, h);
    ctx.save();
    ctx.setLineDash([5, 5]);
    ctx.strokeStyle = 'rgba(224, 38, 63, 0.58)';
    ctx.lineWidth = 1.25;
    ctx.beginPath();
    ctx.moveTo(gTL.x, gTL.y);
    ctx.lineTo(gTR.x, gTR.y);
    ctx.lineTo(gBR.x, gBR.y);
    ctx.lineTo(gBL.x, gBL.y);
    ctx.closePath();
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.font = '700 8.5px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.crimsonLit;
    ctx.fillText('STALE BOUNDS', gTL.x + 4, gTL.y - 5);
    ctx.restore();
  }

  const pTL = project3D({ x: pos.x - hw, y: pos.y - hh, z: pos.z }, cam, w, h);
  const pTR = project3D({ x: pos.x + hw, y: pos.y - hh, z: pos.z }, cam, w, h);
  const pBR = project3D({ x: pos.x + hw, y: pos.y + hh, z: pos.z }, cam, w, h);
  const pBL = project3D({ x: pos.x - hw, y: pos.y + hh, z: pos.z }, cam, w, h);

  if (layer.id === 'user') {
    appState.projectedUserQuad = [pTL, pTR, pBR, pBL];
  }

  const ux = (pTR.x - pTL.x) / layer.w;
  const uy = (pTR.y - pTL.y) / layer.w;
  const vx = (pBL.x - pTL.x) / layer.h;
  const vy = (pBL.y - pTL.y) / layer.h;

  const isTarget =
    (appState.activeKey === 'confirmed' && layer.id === 'native') ||
    (appState.activeKey === 'rung2_confirmed' && layer.id === 'native') ||
    (appState.activeKey === 'partial' && layer.id === 'native') ||
    (appState.activeKey === 'unverifiable' && layer.id === 'cdp') ||
    (appState.activeKey === 'suspected_noop' && layer.id === 'cdp') ||
    (appState.activeKey === 'rung3_cdp' && layer.id === 'cdp') ||
    (appState.activeKey === 'rung4_granted' && layer.id === 'canvas') ||
    (appState.activeKey === 'user_interference' && layer.id === 'user');

  const hitGlow = isTarget && pulseT > 0.45 ? easeOutCubic((pulseT - 0.45) / 0.45) : 0;

  ctx.save();
  ctx.setTransform(ux * dpr, uy * dpr, vx * dpr, vy * dpr, pTL.x * dpr, pTL.y * dpr);

  // Obsidian glass fill (crisp contrast so layers stay sharp and legible)
  drawRoundedRectPath(ctx, 0, 0, layer.w, layer.h, 7);
  ctx.fillStyle = layer.id === 'user' ? 'rgba(20, 17, 22, 0.94)' : 'rgba(23, 20, 24, 0.9)';
  ctx.fill();

  if (hitGlow > 0.01) {
    const sheen = ctx.createLinearGradient(0, 0, layer.w, layer.h);
    sheen.addColorStop(0, `rgba(212, 8, 40, ${0.26 * hitGlow})`);
    sheen.addColorStop(1, 'rgba(10, 10, 12, 0)');
    ctx.fillStyle = sheen;
    ctx.fill();
  }

  // Border hairline
  if (layer.id === 'user') {
    ctx.strokeStyle =
      appState.activeKey === 'user_interference'
        ? PALETTE.crimsonLit
        : appState.camera.hoverUserWindow
          ? PALETTE.ivory
          : 'rgba(244, 233, 212, 0.5)';
    ctx.lineWidth = appState.camera.hoverUserWindow || appState.activeKey === 'user_interference' ? 2 : 1.35;
  } else {
    ctx.strokeStyle = hitGlow > 0.1 ? PALETTE.crimsonLit : 'rgba(244, 233, 212, 0.24)';
    ctx.lineWidth = hitGlow > 0.1 ? 1.85 : 1.1;
  }
  ctx.stroke();

  // Window title bar
  ctx.fillStyle = 'rgba(10, 10, 12, 0.8)';
  ctx.fillRect(1, 1, layer.w - 2, 24);
  ctx.strokeStyle = 'rgba(244, 233, 212, 0.14)';
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(0, 25);
  ctx.lineTo(layer.w, 25);
  ctx.stroke();

  const dotColors = [PALETTE.crimson, 'rgba(244, 233, 212, 0.34)', 'rgba(244, 233, 212, 0.18)'];
  dotColors.forEach((col, i) => {
    ctx.fillStyle = col;
    ctx.beginPath();
    ctx.arc(11 + i * 9, 13, 2.4, 0, Math.PI * 2);
    ctx.fill();
  });

  ctx.font = '700 9.5px ui-monospace, Menlo, monospace';
  ctx.fillStyle = PALETTE.ivory;
  ctx.textAlign = 'left';
  let displayTitle = layer.title;
  if (layer.id === 'cdp') {
    if (appState.activeKey === 'unverifiable') displayTitle = 'ELECTRON (BG)';
    else if (appState.activeKey === 'suspected_noop') displayTitle = 'CHROMIUM WEB';
  }
  ctx.fillText(displayTitle, 39, 16);

  ctx.font = '600 8px ui-monospace, Menlo, monospace';
  ctx.fillStyle = layer.id === 'user' ? PALETTE.crimsonLit : PALETTE.ivoryMid;
  ctx.textAlign = 'right';
  ctx.fillText(layer.zLabel, layer.w - 9, 16);

  // Interior UI chrome per layer
  ctx.textAlign = 'left';
  if (layer.id === 'user') {
    const interfered = appState.activeKey === 'user_interference';
    drawRoundedRectPath(ctx, 10, 33, layer.w - 20, 20, 3);
    ctx.fillStyle = interfered ? 'rgba(212, 8, 40, 0.34)' : 'rgba(244, 233, 212, 0.08)';
    ctx.fill();
    ctx.strokeStyle = interfered ? PALETTE.crimsonLit : 'rgba(244, 233, 212, 0.22)';
    ctx.lineWidth = 1;
    ctx.stroke();

    ctx.font = '700 8.8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.ivory;
    ctx.fillText(interfered ? 'USER INTERFERENCE · YOU WIN' : 'USER FOCUS · UNTOUCHED', 16, 46);

    const lines = [0.76, 0.56, 0.84, 0.42];
    lines.forEach((ratio, idx) => {
      ctx.fillStyle = idx === 1 ? 'rgba(212, 8, 40, 0.44)' : 'rgba(244, 233, 212, 0.17)';
      ctx.fillRect(12, 64 + idx * 12, (layer.w - 24) * ratio, 5.5);
    });

    ctx.font = '600 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = appState.camera.hoverUserWindow ? PALETTE.crimsonLit : PALETTE.ivoryMid;
    ctx.fillText('[CLICK WINDOW TO POKE]', 12, layer.h - 12);
  } else if (layer.id === 'native') {
    const axLit =
      (appState.activeKey === 'confirmed' ||
        appState.activeKey === 'rung2_confirmed' ||
        appState.activeKey === 'partial') &&
      hitGlow > 0.1;

    drawRoundedRectPath(ctx, 10, 34, 126, 30, 3);
    ctx.fillStyle = axLit ? 'rgba(212, 8, 40, 0.3)' : 'rgba(10, 10, 12, 0.65)';
    ctx.fill();
    ctx.strokeStyle = axLit ? PALETTE.crimsonLit : 'rgba(244, 233, 212, 0.22)';
    ctx.lineWidth = axLit ? 1.6 : 1;
    ctx.stroke();

    ctx.font = '700 9px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.ivory;
    ctx.fillText('AXButton "Save"', 18, 52);

    const partialLit = appState.activeKey === 'partial' && hitGlow > 0.1;
    drawRoundedRectPath(ctx, 10, 72, layer.w - 20, 30, 3);
    ctx.fillStyle = partialLit ? 'rgba(212, 8, 40, 0.18)' : 'rgba(10, 10, 12, 0.54)';
    ctx.fill();
    ctx.strokeStyle = partialLit ? PALETTE.crimsonLit : 'rgba(244, 233, 212, 0.16)';
    ctx.lineWidth = partialLit ? 1.4 : 1;
    ctx.stroke();
    ctx.font = '600 8.5px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.ivorySoft;
    ctx.fillText(partialLit ? 'Bounds shifted -> window_changed' : 'AXTextArea · native_appkit', 18, 90);

    ctx.font = '600 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = appState.activeKey === 'partial' ? PALETTE.crimsonLit : PALETTE.ivoryMid;
    ctx.fillText(
      appState.activeKey === 'partial'
        ? 'STEP 0 OK -> MOVED -> HALT'
        : 'com.apple.TextEdit · BG APP',
      12,
      layer.h - 12,
    );
  } else if (layer.id === 'cdp') {
    const cdpLit = appState.activeKey === 'rung3_cdp' && hitGlow > 0.1;
    const electronLit = appState.activeKey === 'unverifiable' && hitGlow > 0.1;
    const noopLit = appState.activeKey === 'suspected_noop' && hitGlow > 0.1;

    ctx.font = '700 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = electronLit || noopLit ? PALETTE.ivorySoft : PALETTE.crimsonLit;
    ctx.fillText(
      electronLit
        ? 'ELECTRON · ECHO-RISK SURFACE'
        : noopLit
          ? 'CHROMIUM · PER-PID MOUSE EVENT'
          : 'ISOLATED_NEW · NO COOKIES',
      11,
      41,
    );

    drawRoundedRectPath(ctx, 10, 50, layer.w - 20, 40, 3);
    ctx.fillStyle = cdpLit
      ? 'rgba(212, 8, 40, 0.28)'
      : electronLit || noopLit
        ? 'rgba(244, 233, 212, 0.12)'
        : 'rgba(10, 10, 12, 0.65)';
    ctx.fill();
    ctx.strokeStyle = cdpLit
      ? PALETTE.crimsonLit
      : electronLit || noopLit
        ? PALETTE.ivory
        : 'rgba(244, 233, 212, 0.2)';
    ctx.lineWidth = cdpLit || electronLit || noopLit ? 1.6 : 1;
    ctx.stroke();

    ctx.font = '600 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.ivoryMid;
    ctx.fillText(
      electronLit
        ? 'surface_kind: "electron"'
        : noopLit
          ? 'surface_kind: "chromium"'
          : 'input[name="secret_key"]',
      17,
      64,
    );

    ctx.font = '700 9px ui-monospace, Menlo, monospace';
    ctx.fillStyle = cdpLit || electronLit || noopLit ? PALETTE.ivory : PALETTE.ivorySoft;
    ctx.fillText(
      electronLit
        ? 'echoed value != state diff'
        : noopLit
          ? '2 stable samples · 0 diff'
          : cdpLit
            ? '[redacted]  (masked)'
            : '••••••••••••',
      17,
      81,
    );

    ctx.font = '600 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = electronLit || noopLit ? PALETTE.crimsonLit : PALETTE.ivoryMid;
    ctx.fillText(
      electronLit
        ? 'DISPATCH_ONLY -> UNVERIFIABLE'
        : noopLit
          ? 'NO-OP -> SWITCH TO RUNG 3 CDP'
          : 'DOM_DIFF · ARIA SNAPSHOT',
      11,
      layer.h - 12,
    );
  } else if (layer.id === 'canvas') {
    ctx.strokeStyle = hitGlow > 0.1 ? PALETTE.crimsonLit : 'rgba(212, 8, 40, 0.48)';
    ctx.lineWidth = 1.2;
    const cx = layer.w * 0.5;
    const cy = 76;
    ctx.beginPath();
    ctx.moveTo(cx, cy - 26);
    ctx.lineTo(cx + 34, cy + 10);
    ctx.lineTo(cx - 34, cy + 10);
    ctx.closePath();
    ctx.moveTo(cx, cy - 26);
    ctx.lineTo(cx, cy + 22);
    ctx.lineTo(cx + 34, cy + 10);
    ctx.moveTo(cx, cy + 22);
    ctx.lineTo(cx - 34, cy + 10);
    ctx.stroke();

    ctx.font = '700 8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.ivorySoft;
    ctx.fillText('OPAQUE GPU SURFACE', 11, 40);
    ctx.fillStyle = hitGlow > 0.1 ? PALETTE.ivory : PALETTE.ivoryMid;
    ctx.fillText(
      appState.activeKey === 'rung4_granted'
        ? '1-SHOT SPENT -> UNVERIFIABLE'
        : appState.activeKey === 'refused'
          ? 'SHIELD HELD -> REFUSED'
          : appState.activeKey === 'rung4_grant_consumed'
            ? 'GRANT CONSUMED -> REFUSED'
            : 'CANVAS_GPU · NO AX TREE',
      11,
      layer.h - 12,
    );
  }

  ctx.restore();

  if (layer.id === 'user') {
    drawUserShield(ctx, pos, layer, cam, w, h, time);
  }
}

function drawUserShield(ctx, pos, layer, cam, w, h, time) {
  const shieldOpen = appState.optInSession && appState.grantState === 'armed';
  const optInConsumed = appState.optInSession && appState.grantState === 'consumed';
  const ripple = appState.anim.shieldRipple;
  const snapFlash = appState.anim.shieldCloseFlash;
  const pad = shieldOpen ? 20 : 10;
  const hw = layer.w / 2 + pad;
  const hh = layer.h / 2 + pad;
  const sz = pos.z + 16;

  const sTL = project3D({ x: pos.x - hw, y: pos.y - hh, z: sz }, cam, w, h);
  const sTR = project3D({ x: pos.x + hw, y: pos.y - hh, z: sz }, cam, w, h);
  const sBR = project3D({ x: pos.x + hw, y: pos.y + hh, z: sz }, cam, w, h);
  const sBL = project3D({ x: pos.x - hw, y: pos.y + hh, z: sz }, cam, w, h);

  ctx.save();
  if (shieldOpen) {
    ctx.strokeStyle = PALETTE.crimsonLit;
    ctx.lineWidth = 2;
    ctx.setLineDash([7, 7]);
    ctx.beginPath();
    ctx.moveTo(sTL.x, sTL.y);
    ctx.lineTo(sTR.x, sTR.y);
    ctx.lineTo(sBR.x, sBR.y);
    ctx.lineTo(sBL.x, sBL.y);
    ctx.closePath();
    ctx.stroke();
    ctx.setLineDash([]);

    ctx.font = '700 8.8px ui-monospace, Menlo, monospace';
    ctx.fillStyle = PALETTE.crimsonLit;
    ctx.textAlign = 'center';
    ctx.fillText('OPT-IN (background_only: false) · 1-SHOT ARMED', (sTL.x + sTR.x) / 2, sTL.y - 7);
  } else {
    const baseAlpha = 0.34 + ripple * 0.55 + snapFlash * 0.45;
    ctx.beginPath();
    ctx.moveTo(sTL.x, sTL.y);
    ctx.lineTo(sTR.x, sTR.y);
    ctx.lineTo(sBR.x, sBR.y);
    ctx.lineTo(sBL.x, sBL.y);
    ctx.closePath();

    if (ripple > 0.02 || snapFlash > 0.02) {
      ctx.fillStyle = `rgba(212, 8, 40, ${0.18 * (ripple + snapFlash)})`;
      ctx.fill();
    }
    ctx.strokeStyle = `rgba(212, 8, 40, ${clamp(baseAlpha, 0.3, 0.95)})`;
    ctx.lineWidth = ripple > 0.05 || snapFlash > 0.05 ? 2.4 : 1.3;
    ctx.stroke();

    if (ripple > 0.02) {
      const center = project3D({ x: pos.x, y: pos.y, z: sz }, cam, w, h);
      for (let i = 0; i < 3; i += 1) {
        const ringT = clamp(1 - ripple + i * 0.16, 0, 1);
        const radius = (20 + ringT * 82) * center.scale;
        ctx.beginPath();
        ctx.arc(center.x, center.y, radius, 0, Math.PI * 2);
        ctx.strokeStyle = `rgba(224, 38, 63, ${(1 - ringT) * 0.72})`;
        ctx.lineWidth = 2;
        ctx.stroke();
      }
    }

    const labelPulse = appState.reducedMotion ? 0.8 : 0.7 + Math.sin(time * 2) * 0.12;
    ctx.font = '700 8.8px ui-monospace, Menlo, monospace';
    ctx.fillStyle =
      ripple > 0.05
        ? PALETTE.ivory
        : snapFlash > 0.05
          ? PALETTE.crimsonLit
          : `rgba(224, 38, 63, ${labelPulse})`;
    ctx.textAlign = 'center';
    let labelText = 'HARD WALL · background_only: true';
    if (optInConsumed) {
      labelText =
        ripple > 0.05
          ? 'GRANT CONSUMED · REFUSED'
          : snapFlash > 0.05
            ? '1-SHOT SPENT · NEXT STRIKE REFUSED'
            : 'OPT-IN (background_only: false) · GRANT CONSUMED';
    } else if (ripple > 0.05) {
      labelText = 'SHIELD HELD · background_only_violation';
    }
    ctx.fillText(labelText, (sTL.x + sTR.x) / 2, sTL.y - 7);
  }
  ctx.restore();
}

function getArcPoints(scenarioKey, time) {
  const nativePos = getLayerPosition(LAYERS[2], time);
  const cdpPos = getLayerPosition(LAYERS[1], time);
  const canvasPos = getLayerPosition(LAYERS[0], time);
  const userPos = getLayerPosition(LAYERS[3], time);

  const start = { ...EMITTER_3D };

  if (scenarioKey === 'confirmed' || scenarioKey === 'partial') {
    const end = { x: nativePos.x - 32, y: nativePos.y - 16, z: nativePos.z + 2 };
    return {
      p0: start,
      p1: { x: -245, y: -110, z: -30 },
      p2: { x: -55, y: -88, z: -22 },
      p3: end,
      behindUser: true,
    };
  }
  if (scenarioKey === 'rung2_confirmed') {
    const end = { x: nativePos.x - 18, y: nativePos.y - 16, z: nativePos.z + 2 };
    return {
      p0: start,
      p1: { x: -235, y: 118, z: -48 },
      p2: { x: -45, y: 102, z: -25 },
      p3: end,
      behindUser: true,
    };
  }
  if (scenarioKey === 'unverifiable' || scenarioKey === 'suspected_noop') {
    const end = { x: cdpPos.x - 16, y: cdpPos.y + (scenarioKey === 'suspected_noop' ? 14 : -8), z: cdpPos.z + 4 };
    return {
      p0: start,
      p1: { x: -210, y: 118, z: -64 },
      p2: { x: 25, y: 92, z: -84 },
      p3: end,
      behindUser: true,
    };
  }
  if (scenarioKey === 'rung3_cdp') {
    const end = { x: cdpPos.x - 16, y: cdpPos.y + 2, z: cdpPos.z + 4 };
    return {
      p0: start,
      p1: { x: -200, y: -125, z: -72 },
      p2: { x: 35, y: -102, z: -88 },
      p3: end,
      behindUser: true,
    };
  }
  if (scenarioKey === 'refused' || scenarioKey === 'rung4_grant_consumed') {
    const shieldPoint = { x: userPos.x - 36, y: userPos.y + 2, z: userPos.z + 18 };
    return {
      p0: start,
      p1: { x: -310, y: -6, z: 58 },
      p2: { x: -245, y: 16, z: 122 },
      p3: shieldPoint,
      behindUser: false,
    };
  }
  if (scenarioKey === 'rung4_granted') {
    const end = { x: canvasPos.x - 8, y: canvasPos.y + 4, z: canvasPos.z + 4 };
    return {
      p0: start,
      p1: { x: -165, y: 48, z: 130 },
      p2: { x: 115, y: -24, z: -45 },
      p3: end,
      behindUser: false,
    };
  }
  return {
    p0: start,
    p1: { x: -285, y: -28, z: 45 },
    p2: { x: -225, y: 10, z: 95 },
    p3: { x: userPos.x - 28, y: userPos.y, z: userPos.z + 10 },
    behindUser: false,
  };
}

function drawBloodArc(ctx, cam, w, h, time, pulseT, pass) {
  const key = appState.anim.pulseScenario;
  if (!key) return;
  const arc = getArcPoints(key, time);

  if (pass === 'behind' && !arc.behindUser) return;
  if (pass === 'front' && arc.behindUser) return;

  const isShieldRebound = key === 'refused' || key === 'rung4_grant_consumed';
  let progress = appState.reducedMotion ? 1 : clamp(pulseT * 1.45, 0, 1);
  if (key === 'user_interference') {
    progress = Math.min(progress, 0.56);
  } else if (key === 'partial') {
    progress = Math.min(progress, 0.84);
  } else if (isShieldRebound && pulseT > 0.5) {
    const reboundT = clamp((pulseT - 0.5) / 0.5, 0, 1);
    progress = 1 - reboundT * 0.4;
  }

  const steps = 40;
  const maxStep = Math.max(2, Math.floor(steps * progress));

  ctx.save();
  ctx.beginPath();
  for (let i = 0; i <= maxStep; i += 1) {
    const t = (i / steps) * (progress / Math.max(0.01, maxStep / steps));
    const pt = project3D(cubicBezier3D(arc.p0, arc.p1, arc.p2, arc.p3, clamp(t, 0, 1)), cam, w, h);
    if (i === 0) ctx.moveTo(pt.x, pt.y);
    else ctx.lineTo(pt.x, pt.y);
  }
  ctx.strokeStyle = 'rgba(212, 8, 40, 0.42)';
  ctx.lineWidth = 6.5;
  ctx.lineCap = 'round';
  ctx.stroke();

  ctx.strokeStyle = key === 'user_interference' ? 'rgba(224, 38, 63, 0.58)' : PALETTE.crimsonLit;
  ctx.lineWidth = 2.2;
  if (key === 'user_interference' || key === 'partial') {
    ctx.setLineDash([7, 6]);
  }
  ctx.stroke();
  ctx.setLineDash([]);

  // Smoothly traveling Blood signal packet along active steady-state arcs (no flashing)
  if (!appState.reducedMotion && key !== 'user_interference' && !isShieldRebound) {
    const flowT = ((time * 0.55) % 1) * progress;
    const flowPt = project3D(cubicBezier3D(arc.p0, arc.p1, arc.p2, arc.p3, flowT), cam, w, h);
    const pGrad = ctx.createRadialGradient(flowPt.x, flowPt.y, 0.5, flowPt.x, flowPt.y, 9);
    pGrad.addColorStop(0, PALETTE.ivory);
    pGrad.addColorStop(0.5, PALETTE.crimsonLit);
    pGrad.addColorStop(1, 'rgba(212, 8, 40, 0)');
    ctx.fillStyle = pGrad;
    ctx.beginPath();
    ctx.arc(flowPt.x, flowPt.y, 9, 0, Math.PI * 2);
    ctx.fill();
  }

  // Leading target lock halo
  const head3D = cubicBezier3D(arc.p0, arc.p1, arc.p2, arc.p3, progress);
  const head = project3D(head3D, cam, w, h);
  const headGrad = ctx.createRadialGradient(head.x, head.y, 1, head.x, head.y, 14);
  headGrad.addColorStop(0, PALETTE.ivory);
  headGrad.addColorStop(0.45, PALETTE.crimsonLit);
  headGrad.addColorStop(1, 'rgba(212, 8, 40, 0)');
  ctx.fillStyle = headGrad;
  ctx.beginPath();
  ctx.arc(head.x, head.y, 14, 0, Math.PI * 2);
  ctx.fill();

  if (appState.anim.shards.length > 0) {
    for (const s of appState.anim.shards) {
      if (s.life <= 0) continue;
      const sp = project3D(s, cam, w, h);
      ctx.globalAlpha = clamp(s.life, 0, 1);
      ctx.fillStyle = s.ivory ? PALETTE.ivory : PALETTE.crimsonLit;
      ctx.fillRect(sp.x - 2, sp.y - 2, 4, 4);
    }
  }
  ctx.restore();
}

function drawArcBadgeOverlay(ctx, cam, w, h, time, pulseT) {
  if (appState.fixturesState !== 'ready') return;
  const key = appState.anim.pulseScenario;
  if (!key) return;
  if (!(pulseT > 0.4 || appState.reducedMotion)) return;
  const arc = getArcPoints(key, time);
  const isShieldRebound = key === 'refused' || key === 'rung4_grant_consumed';
  let progress = appState.reducedMotion ? 1 : clamp(pulseT * 1.45, 0, 1);
  if (key === 'user_interference') progress = Math.min(progress, 0.56);
  else if (key === 'partial') progress = Math.min(progress, 0.84);
  else if (isShieldRebound && pulseT > 0.5) {
    progress = 1 - clamp((pulseT - 0.5) / 0.5, 0, 1) * 0.4;
  }

  const head3D = cubicBezier3D(arc.p0, arc.p1, arc.p2, arc.p3, progress);
  const head = project3D(head3D, cam, w, h);
  const meta = SCENARIO_META[key] || SCENARIO_META.confirmed;
  const badgeAlpha = appState.reducedMotion ? 1 : easeOutCubic((pulseT - 0.4) / 0.3);

  ctx.save();
  ctx.globalAlpha = badgeAlpha;
  ctx.font = '700 9px ui-monospace, Menlo, monospace';
  const textW = ctx.measureText(meta.badge).width;
  const bx = clamp(head.x - textW / 2 - 7, 16, w - textW - 22);
  const by = clamp(head.y - 31, 32, h - 54);
  drawRoundedRectPath(ctx, bx, by, textW + 14, 19, 3);
  ctx.fillStyle = 'rgba(10, 10, 12, 0.94)';
  ctx.fill();
  ctx.strokeStyle = PALETTE.crimsonLit;
  ctx.lineWidth = 1.2;
  ctx.stroke();
  ctx.fillStyle = PALETTE.ivory;
  ctx.textAlign = 'left';
  ctx.fillText(meta.badge, bx + 7, by + 12.5);
  ctx.restore();
}

function spawnAbortShards() {
  const shards = [];
  for (let i = 0; i < 18; i += 1) {
    const angle = (i / 18) * Math.PI * 2;
    shards.push({
      x: -225 + (Math.random() - 0.5) * 28,
      y: 8 + (Math.random() - 0.5) * 24,
      z: 78 + (Math.random() - 0.5) * 25,
      vx: Math.cos(angle) * (45 + Math.random() * 50),
      vy: Math.sin(angle) * (45 + Math.random() * 50),
      vz: (Math.random() - 0.5) * 60,
      life: 1,
      ivory: i % 4 === 0,
    });
  }
  appState.anim.shards = shards;
}

function getOutcomeEntry(key) {
  if (appState.fixtures && appState.fixtures.outcomes && appState.fixtures.outcomes[key]) {
    return appState.fixtures.outcomes[key];
  }
  return null;
}

function getActiveSessionInfo() {
  const defaultManifest = appState.fixtures?.session || null;
  const optInManifest = appState.fixtures?.opt_in_session || null;
  if (appState.optInSession) {
    return {
      label: optInManifest?.label || 'frontend-fg-optin',
      sessionId: 'sess_01j9dracua_optin',
      manifest: optInManifest,
    };
  }
  return {
    label: defaultManifest?.label || 'frontend-qa',
    sessionId: 'sess_01j9dracua0001',
    manifest: defaultManifest,
  };
}

function projectEntryForActiveSession(entry) {
  const activeSession = getActiveSessionInfo();
  if (!appState.optInSession || entry.payload.session_label === activeSession.label) {
    return {
      payload: entry.payload,
      lifecycle: entry.view_lifecycle,
      adapted: false,
      sessionLabel: entry.payload.session_label,
    };
  }

  const swapViewId = (val) => (typeof val === 'string' ? val.replaceAll('v1.fqa001.', 'v1.fgo001.') : val);
  const payload = JSON.parse(JSON.stringify(entry.payload));
  payload.session_label = activeSession.label;
  payload.session_id = activeSession.sessionId;
  if (payload.new_view_id) payload.new_view_id = swapViewId(payload.new_view_id);
  if (payload.evidence?.fresh_view_id) payload.evidence.fresh_view_id = swapViewId(payload.evidence.fresh_view_id);
  if (payload.escalation?.next_call?.args?.session_label) {
    payload.escalation.next_call.args.session_label = activeSession.label;
  }

  const lifecycle = {
    consumed_view_id: swapViewId(entry.view_lifecycle.consumed_view_id),
    token_state: entry.view_lifecycle.token_state,
    new_view_id: swapViewId(entry.view_lifecycle.new_view_id),
    next_rule: swapViewId(entry.view_lifecycle.next_rule),
  };

  return {
    payload,
    lifecycle,
    adapted: true,
    sessionLabel: activeSession.label,
  };
}

function updateHUD() {
  const key = appState.activeKey;
  const meta = key ? SCENARIO_META[key] || null : null;
  const activeSession = getActiveSessionInfo();

  const bgText = !appState.optInSession
    ? `${activeSession.label} · background_only: true`
    : appState.grantState === 'armed'
      ? `${activeSession.label} · background_only: false · 1-shot grant armed`
      : `${activeSession.label} · background_only: false · grant consumed`;
  document.getElementById('hud-bg').textContent = bgText;

  const wallPill = document.getElementById('wall-state-pill');
  wallPill.textContent = !appState.optInSession
    ? 'background_only: true'
    : appState.grantState === 'armed'
      ? 'background_only: false · 1 grant'
      : 'background_only: false · 0 left';

  const grantBtn = document.getElementById('grant-toggle-btn');
  grantBtn.setAttribute('aria-pressed', String(appState.optInSession));
  grantBtn.textContent = appState.optInSession
    ? 'Return to Default Session (background_only: true)'
    : 'Opt-In Session (background_only: false + 1-Shot Grant)';

  const userEventsEl = document.getElementById('hud-user-events');
  userEventsEl.textContent =
    appState.userEvents === 0
      ? '0 · untouched'
      : `${appState.userEvents} · user won`;

  document.querySelectorAll('.scenario-btn').forEach((btn) => {
    const active = Boolean(meta && btn.dataset.scenario === meta.buttonKey);
    btn.classList.toggle('is-active', active);
  });

  document.querySelectorAll('[data-rung2-mode]').forEach((chip) => {
    chip.classList.toggle('is-selected', chip.dataset.rung2Mode === appState.rung2Mode);
  });

  const outcomeEl = document.getElementById('hud-outcome');
  const sourcePillEl = document.getElementById('wire-source-pill');
  const sourceDetailEl = document.getElementById('wire-source-detail');

  if (appState.fixturesState === 'error') {
    const detail = appState.fixturesError || 'network error';
    document.getElementById('hud-rung').textContent = 'unavailable';
    outcomeEl.textContent = 'load_error';
    outcomeEl.className = 'outcome-pill outcome-refused';
    document.getElementById('hud-exit').textContent = '—';
    document.getElementById('hud-summary').textContent =
      `Unable to load static contract fixtures (${detail}). Serve site/ over HTTP to inspect schema-valid ActionResponse payloads.`;
    document.getElementById('canvas-banner').textContent =
      `Static contract fixtures failed to load (${detail}) — reload or serve site/ over HTTP`;
    if (sourcePillEl) {
      sourcePillEl.textContent = 'Load error';
      sourcePillEl.className = 'wire-source-pill wire-source-error';
    }
    if (sourceDetailEl) {
      sourceDetailEl.textContent = `Failed to load ./data/fixtures.json (${detail}).`;
    }
    document.getElementById('view-consumed').textContent = '—';
    document.getElementById('view-state').textContent = 'unavailable';
    document.getElementById('view-returned').textContent = '—';
    document.getElementById('view-rule').textContent =
      'Static fixtures could not be loaded; no simulated outcome is substituted.';
    document.getElementById('wire-token-pill').textContent = 'fixtures unavailable';
    document.getElementById('outcome-json').textContent =
      `Unable to load local static fixtures (${detail}).`;
    return;
  }

  if (appState.fixturesState !== 'ready') {
    document.getElementById('hud-rung').textContent = '—';
    outcomeEl.textContent = 'ready';
    outcomeEl.className = 'outcome-pill outcome-neutral';
    document.getElementById('hud-exit').textContent = '—';
    document.getElementById('hud-summary').textContent =
      'Waiting for static contract fixtures from ./data/fixtures.json (no live desktop is controlled).';
    return;
  }

  if (!key) {
    const sessionNote = appState.optInSession
      ? appState.fixtures.meta?.opt_in_session_note ||
        'Separate opted-in session created with background_only: false. No CLI or RPC command mints foreground grants yet.'
      : 'Default session enforces background_only: true and caps actions at Rung 3.';
    document.getElementById('hud-rung').textContent = '—';
    outcomeEl.textContent = 'ready';
    outcomeEl.className = 'outcome-pill outcome-neutral';
    document.getElementById('hud-exit').textContent = '—';
    document.getElementById('hud-summary').textContent = appState.optInSession
      ? `Switched to opted-in session (${activeSession.label}, background_only: false) with 1 foreground grant armed. Select any rung to inspect its ActionResponse.`
      : `Returned to default session (${activeSession.label}, background_only: true). Select any rung to inspect its ActionResponse.`;
    document.getElementById('canvas-banner').textContent = appState.optInSession
      ? `Session switched -> ${activeSession.label} (background_only: false · 1-shot grant armed) · select a rung`
      : `Session switched -> ${activeSession.label} (background_only: true · hard wall active) · select a rung`;
    if (sourcePillEl) {
      sourcePillEl.textContent = 'Session manifest';
      sourcePillEl.className = 'wire-source-pill wire-source-neutral';
    }
    if (sourceDetailEl) {
      sourceDetailEl.textContent = `${activeSession.label} CapabilityManifest (${sessionNote})`;
    }
    document.getElementById('view-consumed').textContent = '—';
    document.getElementById('view-state').textContent = 'no action dispatched in this session';
    document.getElementById('view-returned').textContent = '—';
    document.getElementById('view-rule').textContent =
      'Select any rung above to dispatch a simulated action and inspect its single-use view token lifecycle.';
    document.getElementById('wire-token-pill').textContent = `${activeSession.label} · ready`;
    document.getElementById('outcome-json').textContent = activeSession.manifest
      ? JSON.stringify(activeSession.manifest, null, 2)
      : 'Select a rung above to inspect a schema-valid ActionResponse.';
    return;
  }

  const entry = getOutcomeEntry(key);
  if (!entry) return;

  const projected = projectEntryForActiveSession(entry);
  const p = projected.payload;
  document.getElementById('hud-rung').textContent = p.rung_used;
  outcomeEl.textContent = p.outcome;
  outcomeEl.className =
    p.outcome === 'confirmed'
      ? 'outcome-pill outcome-confirmed'
      : p.outcome === 'refused'
        ? 'outcome-pill outcome-refused'
        : 'outcome-pill outcome-warn';

  document.getElementById('hud-exit').textContent = String(entry.exit_code);
  document.getElementById('hud-summary').textContent = entry.summary;
  document.getElementById('canvas-banner').textContent = meta ? meta.banner : entry.summary;

  const isCanonical = entry.payload_kind === 'canonical' || Boolean(entry.canonical_fixture);
  if (sourcePillEl) {
    if (projected.adapted) {
      sourcePillEl.textContent = 'Opt-in session view';
      sourcePillEl.className = 'wire-source-pill wire-source-illustrative';
    } else {
      sourcePillEl.textContent = isCanonical ? 'Canonical fixture' : 'Illustrative payload';
      sourcePillEl.className = isCanonical
        ? 'wire-source-pill wire-source-canonical'
        : 'wire-source-pill wire-source-illustrative';
    }
  }
  if (sourceDetailEl) {
    if (projected.adapted) {
      sourceDetailEl.textContent = isCanonical
        ? `Adapted from canonical contract/fixtures/valid/${entry.canonical_fixture} for active session ${projected.sessionLabel} (background_only: false)`
        : `Adapted illustrative ActionResponse for active session ${projected.sessionLabel} (background_only: false)`;
    } else {
      sourceDetailEl.textContent = isCanonical
        ? `Canonical contract/fixtures/valid/${entry.canonical_fixture}`
        : entry.illustrative_note ||
          'Illustrative schema-valid ActionResponse payload (not in contract/fixtures/valid/).';
    }
  }

  const lc = projected.lifecycle;
  document.getElementById('view-consumed').textContent = lc.consumed_view_id;
  document.getElementById('view-state').textContent = lc.token_state;
  document.getElementById('view-returned').textContent = lc.new_view_id ?? 'none (aborted / refused)';
  document.getElementById('view-rule').textContent = lc.next_rule;
  document.getElementById('wire-token-pill').textContent = lc.new_view_id
    ? `${lc.consumed_view_id} -> ${lc.new_view_id}`
    : `${lc.consumed_view_id} -> halted`;
  document.getElementById('outcome-json').textContent = JSON.stringify(p, null, 2);
}

function triggerScenario(key) {
  appState.activeKey = key;
  appState.anim.pulseScenario = key;
  appState.anim.pulseStart = appState.anim.time;
  appState.anim.shards = [];

  if (key === 'refused' || key === 'rung4_grant_consumed') {
    appState.anim.shieldRipple = 1;
  } else if (key === 'rung4_granted') {
    appState.grantState = 'consumed';
    appState.anim.shieldCloseFlash = 1;
  } else if (key === 'user_interference') {
    appState.userEvents += 1;
    appState.anim.userNudge = 1;
    spawnAbortShards();
  }

  updateHUD();
}

function triggerRung4Strike() {
  if (!appState.optInSession) {
    triggerScenario('refused');
  } else if (appState.grantState === 'armed') {
    triggerScenario('rung4_granted');
  } else {
    triggerScenario('rung4_grant_consumed');
  }
}

function setupTablistKeyboard(container, onSelect) {
  const tabs = Array.from(container.querySelectorAll('[role="tab"]'));
  container.addEventListener('keydown', (event) => {
    const idx = tabs.indexOf(document.activeElement);
    if (idx === -1) return;
    let next = idx;
    if (event.key === 'ArrowRight' || event.key === 'ArrowDown') {
      next = (idx + 1) % tabs.length;
    } else if (event.key === 'ArrowLeft' || event.key === 'ArrowUp') {
      next = (idx - 1 + tabs.length) % tabs.length;
    } else if (event.key === 'Home') {
      next = 0;
    } else if (event.key === 'End') {
      next = tabs.length - 1;
    } else {
      return;
    }
    event.preventDefault();
    tabs[next].focus();
    onSelect(tabs[next]);
  });
}

function setupQuickstartTabs() {
  const tablist = document.getElementById('qs-tabs');
  if (!tablist) return;

  const activate = (tab) => {
    const key = tab.dataset.qsTab;
    tablist.querySelectorAll('[role="tab"]').forEach((t) => {
      t.setAttribute('aria-selected', String(t.dataset.qsTab === key));
    });
    document.querySelectorAll('[data-qs-panel]').forEach((panel) => {
      panel.hidden = panel.dataset.qsPanel !== key;
    });
  };

  tablist.addEventListener('click', (event) => {
    const tab = event.target.closest('[role="tab"]');
    if (tab) activate(tab);
  });
  setupTablistKeyboard(tablist, activate);
}

const SITE_MODE_LABELS = { plain: 'Get To The Point', pro: 'Pro Mode' };

// The element a hash points to, but only when Pro Mode is needed to see it.
function findProTarget(hash) {
  const target = hash.length > 1 ? document.getElementById(hash.slice(1)) : null;
  return target?.closest('[data-mode-only="pro"]') ? target : null;
}

function getInitialSiteMode() {
  const requested = new URLSearchParams(window.location.search).get('mode')?.toLowerCase();
  if (requested === 'plain' || requested === 'pro') return requested;
  return findProTarget(window.location.hash) ? 'pro' : 'plain';
}

// Every history entry carries its reading mode, so Back and Forward can restore it.
function writeHistory(method, mode, url) {
  if (window.location.protocol === 'file:') return;
  try {
    window.history[method]({ siteMode: mode }, '', url);
  } catch {
    // The page still works when the browser refuses a history update.
  }
}

function buildSiteUrl(mode, hash = window.location.hash) {
  const url = new URL(window.location.href);
  if (mode === 'pro') url.searchParams.set('mode', 'pro');
  else url.searchParams.delete('mode');
  // A Pro Mode section in a plain URL would reopen Pro Mode on reload.
  url.hash = mode === 'plain' && findProTarget(hash) ? '' : hash;
  return url.href;
}

function scrollToSection(id) {
  const target = document.getElementById(id);
  if (!target) return;
  // Move focus too: the control that was clicked may have just been hidden.
  target.setAttribute('tabindex', '-1');
  target.focus({ preventScroll: true });
  target.scrollIntoView({ behavior: appState.reducedMotion ? 'auto' : 'smooth', block: 'start' });
}

function setSiteMode(mode, { updateUrl = true, announce = true, hash, scrollTargetId = null } = {}) {
  const changed = document.documentElement.dataset.siteMode !== mode;
  if (updateUrl) {
    const url = buildSiteUrl(mode, hash);
    if (changed || url !== window.location.href) writeHistory('pushState', mode, url);
  }
  document.documentElement.dataset.siteMode = mode;
  document.querySelectorAll('[data-mode-only]').forEach((el) => {
    el.hidden = el.dataset.modeOnly !== mode;
  });
  document.querySelectorAll('[data-mode-switch]').forEach((btn) => {
    const active = btn.dataset.modeSwitch === mode;
    btn.classList.toggle('is-active', active);
    if (btn.hasAttribute('aria-selected')) btn.setAttribute('aria-selected', String(active));
  });
  const status = document.getElementById('mode-live-status');
  if (status && announce && changed) status.textContent = `Reading mode: ${SITE_MODE_LABELS[mode]}.`;
  if (mode === 'pro') {
    // The canvas has no size while hidden: re-measure it now, and again after the browser lays it out.
    window.dispatchEvent(new Event('resize'));
    window.requestAnimationFrame(() => window.dispatchEvent(new Event('resize')));
  }
  if (scrollTargetId) scrollToSection(scrollTargetId);
}

function setupSiteModes() {
  const activate = (btn) => {
    setSiteMode(btn.dataset.modeSwitch, { scrollTargetId: btn.dataset.scrollTarget ?? null });
  };
  document.querySelectorAll('[data-mode-switch]').forEach((btn) => {
    btn.addEventListener('click', () => activate(btn));
  });
  const tablist = document.getElementById('mode-tabs');
  if (tablist) setupTablistKeyboard(tablist, activate);

  document.querySelectorAll('a[href^="#"]').forEach((link) => {
    const hash = link.getAttribute('href');
    const target = findProTarget(hash);
    link.addEventListener('click', (event) => {
      const opensElsewhere = event.metaKey || event.ctrlKey || event.shiftKey || event.altKey;
      if (opensElsewhere) return;
      if (document.documentElement.dataset.siteMode === 'pro') {
        // Pro Mode may rest on the hash alone, which this link is about to replace. Name it in the URL first.
        const url = buildSiteUrl('pro');
        if (url !== window.location.href) writeHistory('replaceState', 'pro', url);
        return;
      }
      if (!target) return;
      event.preventDefault();
      setSiteMode('pro', { hash, scrollTargetId: target.id });
    });
  });

  const proTargetId = (mode) => (mode === 'pro' ? findProTarget(window.location.hash)?.id ?? null : null);

  // Back and Forward already moved the URL, so these two handlers never write history.
  window.addEventListener('popstate', (event) => {
    const saved = event.state?.siteMode;
    const mode = saved === 'plain' || saved === 'pro' ? saved : getInitialSiteMode();
    setSiteMode(mode, { updateUrl: false, announce: true, scrollTargetId: proTargetId(mode) });
  });
  window.addEventListener('hashchange', () => {
    // An explicit ?mode=plain wins over the hash, the same as on load.
    if (document.documentElement.dataset.siteMode === 'pro' || getInitialSiteMode() !== 'pro') return;
    const target = findProTarget(window.location.hash);
    if (target) setSiteMode('pro', { updateUrl: false, scrollTargetId: target.id });
  });

  // The browser cannot jump to a section that was still hidden at load, so scroll there now.
  const initialMode = getInitialSiteMode();
  writeHistory('replaceState', initialMode, window.location.href);
  setSiteMode(initialMode, { updateUrl: false, announce: false, scrollTargetId: proTargetId(initialMode) });
}

function setupCopyButtons() {
  document.querySelectorAll('[data-copy-target]').forEach((btn) => {
    const originalLabel = btn.textContent;
    btn.addEventListener('click', async () => {
      const targetId = btn.dataset.copyTarget;
      const source = document.getElementById(targetId);
      const status = document.querySelector(`[data-copy-status="${targetId}"]`);
      if (!source) return;
      const text = source.textContent.trim();
      try {
        await navigator.clipboard.writeText(text);
        btn.textContent = 'Copied';
        if (status) status.textContent = 'Copied to clipboard.';
        window.setTimeout(() => {
          btn.textContent = originalLabel;
        }, 1600);
      } catch {
        if (status) status.textContent = 'Clipboard unavailable; select and copy the block above.';
      }
    });
  });
}

function setupCanvasEngine() {
  const canvas = document.getElementById('desktop-3d-canvas');
  const stage = document.getElementById('canvas-stage');
  if (!canvas || !stage) return;
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  let width = 960;
  let height = 356;
  let dpr = Math.min(window.devicePixelRatio || 1, 2);

  function resize() {
    const rect = stage.getBoundingClientRect();
    width = Math.max(260, Math.round(rect.width));
    height = Math.max(240, Math.round(rect.height));
    dpr = Math.min(window.devicePixelRatio || 1, 2);
    canvas.width = Math.round(width * dpr);
    canvas.height = Math.round(height * dpr);
  }

  resize();
  window.addEventListener('resize', resize);

  const TAP_MOVE_THRESHOLD_PX = 8;
  const pokeGesture = {
    active: false,
    pointerId: null,
    startX: 0,
    startY: 0,
    moved: false,
  };
  const touchOrbit = {
    pending: false,
    pointerId: null,
    startX: 0,
    startY: 0,
  };

  canvas.addEventListener('pointerdown', (event) => {
    const rect = canvas.getBoundingClientRect();
    const x = event.clientX - rect.left;
    const y = event.clientY - rect.top;

    if (pointInQuad(x, y, appState.projectedUserQuad)) {
      // Track pointer travel distance until pointerup so vertical touch scrolling never fires a poke.
      pokeGesture.active = true;
      pokeGesture.pointerId = event.pointerId;
      pokeGesture.startX = event.clientX;
      pokeGesture.startY = event.clientY;
      pokeGesture.moved = false;
      return;
    }

    if (event.pointerType === 'touch') {
      touchOrbit.pending = true;
      touchOrbit.pointerId = event.pointerId;
      touchOrbit.startX = event.clientX;
      touchOrbit.startY = event.clientY;
      appState.camera.dragStartX = event.clientX;
      appState.camera.dragStartY = event.clientY;
      return;
    }

    appState.camera.dragging = true;
    appState.camera.dragStartX = event.clientX;
    appState.camera.dragStartY = event.clientY;
    canvas.classList.add('is-dragging');
    canvas.setPointerCapture(event.pointerId);
  });

  canvas.addEventListener('pointermove', (event) => {
    const rect = canvas.getBoundingClientRect();
    const x = event.clientX - rect.left;
    const y = event.clientY - rect.top;

    if (pokeGesture.active && pokeGesture.pointerId === event.pointerId) {
      const dist = Math.hypot(event.clientX - pokeGesture.startX, event.clientY - pokeGesture.startY);
      if (dist > TAP_MOVE_THRESHOLD_PX) {
        pokeGesture.moved = true;
      }
      return;
    }

    if (touchOrbit.pending && touchOrbit.pointerId === event.pointerId) {
      const totalDx = event.clientX - touchOrbit.startX;
      const totalDy = event.clientY - touchOrbit.startY;
      const dist = Math.hypot(totalDx, totalDy);
      if (dist > 6) {
        touchOrbit.pending = false;
        if (Math.abs(totalDx) > Math.abs(totalDy)) {
          appState.camera.dragging = true;
          appState.camera.dragStartX = event.clientX;
          appState.camera.dragStartY = event.clientY;
          canvas.classList.add('is-dragging');
          try {
            canvas.setPointerCapture(event.pointerId);
          } catch {
            // Pointer capture can be unavailable if browser already claimed touch gesture.
          }
        }
      }
      return;
    }

    if (appState.camera.dragging) {
      const dx = event.clientX - appState.camera.dragStartX;
      const dy = event.clientY - appState.camera.dragStartY;
      appState.camera.dragStartX = event.clientX;
      appState.camera.dragStartY = event.clientY;
      appState.camera.targetYaw = clamp(appState.camera.targetYaw + dx * 0.0055, -0.78, 0.55);
      appState.camera.targetPitch = clamp(appState.camera.targetPitch + dy * 0.0045, -0.22, 0.45);
      return;
    }

    const hoveringUser = pointInQuad(x, y, appState.projectedUserQuad);
    appState.camera.hoverUserWindow = hoveringUser;
    canvas.classList.toggle('is-hover-user', hoveringUser);

    if (!appState.reducedMotion) {
      const nx = (x / width - 0.5) * 2;
      const ny = (y / height - 0.5) * 2;
      appState.camera.parallaxYaw = nx * 0.05;
      appState.camera.parallaxPitch = ny * 0.03;
    }
  });

  const endDrag = () => {
    appState.camera.dragging = false;
    touchOrbit.pending = false;
    touchOrbit.pointerId = null;
    canvas.classList.remove('is-dragging');
  };

  canvas.addEventListener('pointerup', (event) => {
    if (pokeGesture.active && pokeGesture.pointerId === event.pointerId) {
      const dist = Math.hypot(event.clientX - pokeGesture.startX, event.clientY - pokeGesture.startY);
      const wasTap = !pokeGesture.moved && dist <= TAP_MOVE_THRESHOLD_PX;
      pokeGesture.active = false;
      pokeGesture.pointerId = null;
      if (wasTap) {
        const rect = canvas.getBoundingClientRect();
        const x = event.clientX - rect.left;
        const y = event.clientY - rect.top;
        if (pointInQuad(x, y, appState.projectedUserQuad)) {
          triggerScenario('user_interference');
        }
      }
    }
    endDrag();
  });

  canvas.addEventListener('pointercancel', () => {
    pokeGesture.active = false;
    pokeGesture.pointerId = null;
    pokeGesture.moved = false;
    endDrag();
  });

  canvas.addEventListener('pointerleave', () => {
    pokeGesture.active = false;
    pokeGesture.pointerId = null;
    pokeGesture.moved = false;
    endDrag();
    appState.camera.hoverUserWindow = false;
    canvas.classList.remove('is-hover-user');
    appState.camera.parallaxYaw = 0;
    appState.camera.parallaxPitch = 0;
  });

  canvas.addEventListener('dblclick', () => {
    appState.camera.targetYaw = -0.22;
    appState.camera.targetPitch = 0.1;
  });

  let lastTs = performance.now();

  function renderFrame(ts) {
    const dt = Math.min(0.05, Math.max(0.001, (ts - lastTs) / 1000));
    lastTs = ts;
    appState.anim.time += dt;

    const damp = appState.reducedMotion ? 1 : 1 - Math.exp(-8 * dt);
    appState.camera.yaw = lerp(appState.camera.yaw, appState.camera.targetYaw, damp);
    appState.camera.pitch = lerp(appState.camera.pitch, appState.camera.targetPitch, damp);

    if (appState.anim.shieldRipple > 0) {
      appState.anim.shieldRipple = Math.max(0, appState.anim.shieldRipple - dt * 1.05);
    }
    if (appState.anim.shieldCloseFlash > 0) {
      appState.anim.shieldCloseFlash = Math.max(0, appState.anim.shieldCloseFlash - dt * 0.9);
    }
    if (appState.anim.userNudge > 0) {
      appState.anim.userNudge = Math.max(0, appState.anim.userNudge - dt * 2.1);
    }
    const targetShift = appState.activeKey === 'partial' ? 1 : 0;
    appState.anim.nativeShift = lerp(
      appState.anim.nativeShift,
      targetShift,
      appState.reducedMotion ? 1 : 1 - Math.exp(-6 * dt),
    );

    for (const s of appState.anim.shards) {
      s.x += s.vx * dt;
      s.y += s.vy * dt;
      s.z += s.vz * dt;
      s.life = Math.max(0, s.life - dt * 1.15);
    }

    const pulseT = clamp((appState.anim.time - appState.anim.pulseStart) / appState.anim.pulseDuration, 0, 1);

    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, height);

    drawPerspectiveGrid(ctx, appState.camera, width, height);
    drawEmitter(ctx, appState.camera, width, height, appState.anim.time);

    const bgLayers = LAYERS.filter((l) => l.id !== 'user').sort((a, b) => {
      const za = rotate3D(a, appState.camera.yaw, appState.camera.pitch).z;
      const zb = rotate3D(b, appState.camera.yaw, appState.camera.pitch).z;
      return za - zb;
    });

    for (const layer of bgLayers) {
      drawWindowCard(ctx, layer, appState.camera, width, height, dpr, appState.anim.time, pulseT);
    }

    drawBloodArc(ctx, appState.camera, width, height, appState.anim.time, pulseT, 'behind');

    const userLayer = LAYERS[3];
    drawWindowCard(ctx, userLayer, appState.camera, width, height, dpr, appState.anim.time, pulseT);

    drawBloodArc(ctx, appState.camera, width, height, appState.anim.time, pulseT, 'front');
    drawArcBadgeOverlay(ctx, appState.camera, width, height, appState.anim.time, pulseT);

    drawCornerReticles(ctx, width, height, appState.camera);
    window.requestAnimationFrame(renderFrame);
  }

  window.requestAnimationFrame(renderFrame);
}

async function init() {
  reducedMotionQuery.addEventListener('change', (event) => {
    appState.reducedMotion = event.matches;
    if (appState.reducedMotion) {
      appState.camera.parallaxYaw = 0;
      appState.camera.parallaxPitch = 0;
    }
  });

  document.querySelectorAll('.scenario-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
      const key = btn.dataset.scenario;
      if (key === 'rung4_strike') {
        triggerRung4Strike();
      } else if (key === 'rung2_confirmed') {
        triggerScenario(appState.rung2Mode);
      } else {
        triggerScenario(key);
      }
    });
  });

  document.querySelectorAll('[data-rung2-mode]').forEach((chip) => {
    chip.addEventListener('click', () => {
      appState.rung2Mode = chip.dataset.rung2Mode;
      triggerScenario(appState.rung2Mode);
    });
  });

  const grantBtn = document.getElementById('grant-toggle-btn');
  grantBtn.addEventListener('click', () => {
    appState.optInSession = !appState.optInSession;
    appState.grantState = appState.optInSession ? 'armed' : 'none';
    appState.activeKey = null;
    appState.anim.pulseScenario = null;
    appState.anim.shards = [];
    appState.anim.shieldRipple = 0;
    appState.anim.userNudge = 0;
    appState.anim.shieldCloseFlash = appState.optInSession ? 0 : 0.65;
    updateHUD();
  });

  const resetBtn = document.getElementById('reset-camera-btn');
  resetBtn.addEventListener('click', () => {
    appState.camera.targetYaw = -0.22;
    appState.camera.targetPitch = 0.1;
  });

  const wireDrawer = document.getElementById('wire-inspector');
  const toggleHint = wireDrawer?.querySelector('.wire-toggle-hint');
  wireDrawer?.addEventListener('toggle', () => {
    if (toggleHint) {
      toggleHint.textContent = wireDrawer.open ? 'Collapse' : 'Expand';
    }
  });

  setupSiteModes();
  setupQuickstartTabs();
  setupCopyButtons();
  setupCanvasEngine();
  updateHUD();

  try {
    const res = await fetch('./data/fixtures.json');
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const parsed = await res.json();
    if (!parsed || typeof parsed !== 'object' || !parsed.outcomes) {
      throw new Error('malformed fixtures payload');
    }
    appState.fixtures = parsed;
    appState.fixturesState = 'ready';
    appState.fixturesError = '';
    if (appState.activeKey === null && !appState.optInSession) {
      appState.activeKey = 'confirmed';
      appState.anim.pulseScenario = 'confirmed';
      appState.anim.pulseStart = appState.anim.time - 1.1;
    }
    updateHUD();
  } catch (err) {
    appState.fixtures = null;
    appState.fixturesState = 'error';
    appState.fixturesError = err instanceof Error ? err.message : String(err);
    appState.activeKey = null;
    appState.anim.pulseScenario = null;
    updateHUD();
  }
}

init();
