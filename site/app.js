// Dracua static interactive explorer (zero dependencies, local fixtures only).

const RUNG_DETAILS = {
  rung1_accessibility: {
    title: 'Rung 1: Background Accessibility Action',
    route: 'ax_action',
    summary: 'Dispatches native accessibility actions directly to the target process without raising the window or moving the cursor, then verifies with a targeted subtree diff.',
    fit: {
      native_appkit: {
        status: 'Allowed',
        pill: 'status-allowed',
        wall: 'Passes background_only: true',
        surfaceFit: 'Preferred for native_appkit',
        escalation: 'none (confirmed via ax_diff)',
        decision: 'dispatch_background',
        requiresGrant: false,
      },
      electron: {
        status: 'Caution',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Partial AX tree; text views carry echo_risk: true',
        escalation: 'verify_postcondition (echoed value alone is unverifiable)',
        decision: 'dispatch_background_with_postcondition',
        requiresGrant: false,
      },
      chromium: {
        status: 'Skip -> Rung 3',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Browser web content routes to Rung 3 CDP before AX',
        escalation: 'switch_to_browser_cdp',
        decision: 'skip_to_rung3_cdp',
        requiresGrant: false,
      },
      canvas_gpu: {
        status: 'Unsupported',
        pill: 'status-refused',
        wall: 'Blocked at surface check (ax_tree_unavailable)',
        surfaceFit: 'No semantic accessibility tree on canvas_gpu',
        escalation: 'escalate_rung -> rung2_background_pixel or rung4_foreground_hid',
        decision: 'skip_ax_unavailable',
        requiresGrant: false,
      },
    },
  },
  rung2_background_pixel: {
    title: 'Rung 2: Background Event to One Process',
    route: 'macos_pid_event',
    summary: 'Posts window-local background events to one target PID via dynamically loaded transport without activating the window, using state-predicate waits and zero fixed sleeps.',
    fit: {
      native_appkit: {
        status: 'Allowed',
        pill: 'status-allowed',
        wall: 'Passes background_only: true',
        surfaceFit: 'Fallback when a native control lacks AXPress',
        escalation: 'none if fresh readback confirms state change',
        decision: 'dispatch_pid_event',
        requiresGrant: false,
      },
      electron: {
        status: 'Unverifiable Risk',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Works for shortcuts, but echo_risk surfaces require verification',
        escalation: 'verify_postcondition',
        decision: 'dispatch_pid_event_verify',
        requiresGrant: false,
      },
      chromium: {
        status: 'Skip -> Rung 3',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Per-PID mouse events are unreliable on Chromium web content',
        escalation: 'switch_to_browser_cdp',
        decision: 'prefer_rung3_cdp',
        requiresGrant: false,
      },
      canvas_gpu: {
        status: 'Refused / No-Op',
        pill: 'status-refused',
        wall: 'background_only: true blocks automatic Rung 4 fallback',
        surfaceFit: 'Pointer-reading GPU canvases reject background events',
        escalation: 'request_foreground_permission (next_rung: rung4_foreground_hid)',
        decision: 'refused_background_unavailable',
        requiresGrant: true,
      },
    },
  },
  rung3_browser_cdp: {
    title: 'Rung 3: Browser DevTools Channel (Isolated Profile)',
    route: 'cdp_input',
    summary: 'Drives web pages through a typed CDP channel with an isolated profile by default, returning ARIA snapshots and DOM diffs without touching your signed-in browser.',
    fit: {
      native_appkit: {
        status: 'Not Applicable',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Native AppKit windows do not expose a CDP endpoint',
        escalation: 'use rung1_accessibility',
        decision: 'not_applicable_native_app',
        requiresGrant: false,
      },
      electron: {
        status: 'Allowed (Opt-In)',
        pill: 'status-allowed',
        wall: 'Passes background_only: true',
        surfaceFit: 'Available when the Electron target exposes a permitted CDP port',
        escalation: 'none (confirmed via dom_diff)',
        decision: 'dispatch_cdp_isolated',
        requiresGrant: false,
      },
      chromium: {
        status: 'Preferred',
        pill: 'status-allowed',
        wall: 'Passes background_only: true',
        surfaceFit: 'Primary rung for Chromium and web pages (isolated_new profile)',
        escalation: 'request_profile_grant only if a signed-in profile is needed',
        decision: 'dispatch_cdp_isolated',
        requiresGrant: false,
      },
      canvas_gpu: {
        status: 'WebGL Only',
        pill: 'status-warn',
        wall: 'Passes background_only: true',
        surfaceFit: 'Applies only to browser-hosted canvases, not native GPU apps',
        escalation: 'request_foreground_permission for native GPU windows',
        decision: 'cdp_only_if_browser_canvas',
        requiresGrant: false,
      },
    },
  },
  rung4_foreground_hid: {
    title: 'Rung 4: One-Shot Foreground Action',
    route: 'foreground_hid',
    summary: 'Last-resort foreground input. Strictly blocked while background_only: true is active; even when enabled, requires a human-approved one-shot grant that expires after one action.',
    fit: {
      native_appkit: {
        status: 'Grant Required',
        pill: 'status-warn',
        wall: 'Requires one-shot foreground_grant_id (max_actions: 1)',
        surfaceFit: 'Unnecessary for native_appkit; prefer Rung 1',
        escalation: 'use rung1_accessibility instead of foreground',
        decision: 'require_one_shot_grant',
        requiresGrant: true,
      },
      electron: {
        status: 'Grant Required',
        pill: 'status-warn',
        wall: 'Requires one-shot foreground_grant_id (max_actions: 1)',
        surfaceFit: 'Last resort after Rung 1, Rung 2, and Rung 3 CDP',
        escalation: 'request_foreground_permission',
        decision: 'require_one_shot_grant',
        requiresGrant: true,
      },
      chromium: {
        status: 'Grant Required',
        pill: 'status-warn',
        wall: 'Requires one-shot foreground_grant_id (max_actions: 1)',
        surfaceFit: 'Unnecessary for Chromium; prefer Rung 3 CDP',
        escalation: 'switch_to_browser_cdp',
        decision: 'require_one_shot_grant',
        requiresGrant: true,
      },
      canvas_gpu: {
        status: 'Grant Required',
        pill: 'status-warn',
        wall: 'Requires one-shot foreground_grant_id (max_actions: 1)',
        surfaceFit: 'Required when canvas_gpu ignores background events',
        escalation: 'request_foreground_permission',
        decision: 'dispatch_with_one_shot_grant',
        requiresGrant: true,
      },
    },
  },
};

const state = {
  rung: 'rung1_accessibility',
  surface: 'native_appkit',
  backgroundOnly: true,
  outcome: 'confirmed',
  fixtures: null,
};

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

function renderLadder() {
  const rungInfo = RUNG_DETAILS[state.rung];
  const base = rungInfo.fit[state.surface];
  const blockedByWall = state.rung === 'rung4_foreground_hid' && state.backgroundOnly;

  const statusText = blockedByWall ? 'Refused (Hard Wall)' : base.status;
  const pillClass = blockedByWall ? 'status-refused' : base.pill;
  let wallText;
  if (blockedByWall) {
    wallText = 'Blocked: background_only: true refuses Rung 4 (background_only_violation)';
  } else if (state.rung === 'rung4_foreground_hid') {
    wallText = 'background_only: false -> still requires one-shot foreground_grant_id (dies after 1 action)';
  } else if (!state.backgroundOnly && state.rung === 'rung2_background_pixel' && state.surface === 'canvas_gpu') {
    wallText = 'background_only: false -> Rung 4 still requires a one-shot foreground_grant_id (no automatic fallback)';
  } else if (!state.backgroundOnly && base.wall === 'Passes background_only: true') {
    wallText = 'Passes background_only: false (background rung still preferred)';
  } else {
    wallText = base.wall;
  }
  const escalationText = blockedByWall
    ? 'request_foreground_permission (requires_authorization: true, retryable: false)'
    : base.escalation;

  document.getElementById('ladder-title').textContent = rungInfo.title;
  document.getElementById('ladder-summary').textContent = rungInfo.summary;
  document.getElementById('ladder-route').textContent = rungInfo.route;
  document.getElementById('ladder-wall').textContent = wallText;
  document.getElementById('ladder-surface-fit').textContent = base.surfaceFit;
  document.getElementById('ladder-escalation').textContent = escalationText;

  const pill = document.getElementById('ladder-status');
  pill.textContent = statusText;
  pill.className = `status-pill ${pillClass}`;

  const preview = blockedByWall
    ? {
        simulated: true,
        surface_kind: state.surface,
        background_only: true,
        requested_rung: state.rung,
        outcome: 'refused',
        refusal_code: 'background_only_violation',
        failure_stage: 'policy',
        escalation: {
          recommended_action: 'request_foreground_permission',
          next_rung: 'rung4_foreground_hid',
          requires_authorization: true,
          retryable: false,
        },
      }
    : {
        simulated: true,
        surface_kind: state.surface,
        background_only: state.backgroundOnly,
        selected_rung: state.rung,
        route: rungInfo.route,
        decision: base.decision,
        requires_foreground_grant: base.requiresGrant,
        escalation_hint: escalationText,
      };

  document.getElementById('ladder-json').textContent = JSON.stringify(preview, null, 2);

  const tabs = document.querySelectorAll('#rung-tabs [role="tab"]');
  tabs.forEach((tab) => {
    const active = tab.dataset.rung === state.rung;
    tab.setAttribute('aria-selected', String(active));
    if (active) {
      document.getElementById('ladder-panel').setAttribute('aria-labelledby', tab.id);
    }
  });
}

function renderOutcome() {
  if (!state.fixtures || !state.fixtures.outcomes) return;
  const entry = state.fixtures.outcomes[state.outcome];
  if (!entry) return;
  const p = entry.payload;

  document.getElementById('outcome-title').textContent = p.outcome;
  document.getElementById('outcome-summary').textContent = entry.summary;

  const exitEl = document.getElementById('outcome-exit');
  exitEl.textContent = `Exit ${entry.exit_code}`;
  exitEl.className =
    entry.exit_code === 0
      ? 'status-pill status-allowed'
      : entry.exit_code === 2
        ? 'status-pill status-refused'
        : 'status-pill status-warn';

  document.getElementById('outcome-evidence-kind').textContent = p.evidence.kind;
  document.getElementById('outcome-evidence-flags').textContent = `${p.evidence.trustworthy} / ${p.evidence.changed}`;
  document.getElementById('outcome-rung').textContent = p.rung_used;
  document.getElementById('outcome-escalation').textContent = p.escalation
    ? p.escalation.recommended_action
    : 'none';

  document.getElementById('view-consumed').textContent = entry.view_lifecycle.consumed_view_id;
  document.getElementById('view-state').textContent = entry.view_lifecycle.token_state;
  document.getElementById('view-returned').textContent = entry.view_lifecycle.new_view_id ?? 'none (refused before dispatch)';
  document.getElementById('view-rule').textContent = entry.view_lifecycle.next_rule;

  document.getElementById('outcome-json').textContent = JSON.stringify(p, null, 2);

  const tabs = document.querySelectorAll('#outcome-tabs [role="tab"]');
  tabs.forEach((tab) => {
    const active = tab.dataset.outcome === state.outcome;
    tab.setAttribute('aria-selected', String(active));
    if (active) {
      document.getElementById('outcome-panel').setAttribute('aria-labelledby', tab.id);
    }
  });
}

function setupCopyButtons() {
  document.querySelectorAll('[data-copy-target]').forEach((btn) => {
    btn.addEventListener('click', async () => {
      const targetId = btn.dataset.copyTarget;
      const source = document.getElementById(targetId);
      const status = document.querySelector(`[data-copy-status="${targetId}"]`);
      if (!source) return;
      const text = source.textContent.trim();
      try {
        await navigator.clipboard.writeText(text);
        if (status) status.textContent = 'Copied to clipboard.';
      } catch {
        if (status) status.textContent = 'Clipboard unavailable; select and copy the block above.';
      }
    });
  });
}

async function init() {
  const bgToggle = document.getElementById('bg-toggle');
  bgToggle.addEventListener('click', () => {
    state.backgroundOnly = !state.backgroundOnly;
    bgToggle.setAttribute('aria-pressed', String(state.backgroundOnly));
    bgToggle.textContent = `background_only: ${state.backgroundOnly}`;
    renderLadder();
  });

  const surfaceSelect = document.getElementById('surface-select');
  surfaceSelect.addEventListener('change', () => {
    state.surface = surfaceSelect.value;
    renderLadder();
  });

  const rungTabs = document.getElementById('rung-tabs');
  rungTabs.addEventListener('click', (event) => {
    const tab = event.target.closest('[role="tab"]');
    if (!tab) return;
    state.rung = tab.dataset.rung;
    renderLadder();
  });
  setupTablistKeyboard(rungTabs, (tab) => {
    state.rung = tab.dataset.rung;
    renderLadder();
  });

  const outcomeTabs = document.getElementById('outcome-tabs');
  outcomeTabs.addEventListener('click', (event) => {
    const tab = event.target.closest('[role="tab"]');
    if (!tab) return;
    state.outcome = tab.dataset.outcome;
    renderOutcome();
  });
  setupTablistKeyboard(outcomeTabs, (tab) => {
    state.outcome = tab.dataset.outcome;
    renderOutcome();
  });

  setupCopyButtons();
  renderLadder();

  try {
    const res = await fetch('./data/fixtures.json');
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    state.fixtures = await res.json();
    renderOutcome();
  } catch (err) {
    const jsonEl = document.getElementById('outcome-json');
    if (jsonEl) {
      jsonEl.textContent = `Unable to load local static fixtures (${err.message}).`;
    }
  }
}

init();
