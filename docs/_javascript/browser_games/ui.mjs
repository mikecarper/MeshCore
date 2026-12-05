export function element(tag, text, className) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (className) node.className = className;
  return node;
}

const gameActions = new WeakMap();

export function button(text, action, { label = text, className, disabled = false, pressed, key = label,
  parameters, validParameters, local = false } = {}) {
  const node = element('button', text, className);
  node.type = 'button';
  node.disabled = disabled;
  node.setAttribute('aria-label', label);
  node.dataset.gameKey = key;
  if (pressed !== undefined) node.setAttribute('aria-pressed', String(pressed));
  if (action) {
    node.onclick = () => action();
    if (!local) gameActions.set(node, { action, parameters, validParameters });
  }
  return node;
}

export function grid(columns, className = '') {
  const node = element('div', undefined, `game-grid ${className}`);
  node.style.setProperty('--columns', columns);
  node.addEventListener('keydown', (event) => {
    const step = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -columns, ArrowDown: columns }[event.key];
    if (!step || event.target.parentElement !== node) return;
    const cells = [...node.children];
    const from = cells.indexOf(event.target);
    for (let to = from + step; to >= 0 && to < cells.length; to += step) {
      if (Math.abs(step) === 1 && columns > 1 && Math.floor(to / columns) !== Math.floor(from / columns)) break;
      if (cells[to].tagName !== 'BUTTON' || cells[to].disabled) continue;
      event.preventDefault();
      cells[to].focus();
      break;
    }
  });
  return node;
}

export function range(size) {
  return Array.from({ length: size }, (_, index) => index);
}

export function choose(values, random = Math.random) {
  return values[Math.floor(random() * values.length)];
}

export function shuffle(values, random = Math.random) {
  const result = [...values];
  for (let i = result.length - 1; i > 0; i--) {
    const j = Math.floor(random() * (i + 1));
    [result[i], result[j]] = [result[j], result[i]];
  }
  return result;
}

export function playable(render, online) {
  const root = element('div', undefined, 'game-play');
  const status = element('p', '', 'game-status');
  status.setAttribute('role', 'status');
  const content = element('div', undefined, 'game-content');
  root.append(status, content);
  const draw = () => {
    const focused = root.contains(document.activeElement) ? document.activeElement : null;
    const key = focused?.dataset.gameKey;
    const next = render(draw);
    status.textContent = next.status;
    content.replaceChildren(...next.body);
    if (online) {
      const controls = [...content.querySelectorAll('button')].filter((node) => gameActions.has(node));
      online.bind(next.actor, controls.map((node, index) => {
        const entry = gameActions.get(node);
        const available = !node.disabled;
        if (available) node.onclick = () => online.act(index, entry.parameters?.() ?? []);
        return { ...entry, available, node };
      }), next.flush);
    }
    if (focused && !focused.isConnected) {
      const controls = [...content.querySelectorAll('button:not(:disabled), input:not(:disabled), select:not(:disabled)')];
      (controls.find((control) => key && control.dataset.gameKey === key) ?? controls[0])?.focus({ preventScroll: true });
    }
  };
  draw();
  return root;
}

export function actions(...children) {
  const row = element('div', undefined, 'game-actions');
  row.append(...children);
  return row;
}

export function startPrompt(draw, counts, start) {
  return actions(...counts.map((count) => button(count === 1 ? 'Solo' : `${count} players`, () => {
    start(count);
    draw();
  })));
}
