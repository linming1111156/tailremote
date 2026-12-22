import { t } from './i18n.js';
import { el, segmentedField } from './panel-stream.js';

function keyName(code) {
  const special = { Space: 'SPACE', ShiftLeft: 'SHIFT', ShiftRight: 'SHIFT', ControlLeft: 'CTRL', ControlRight: 'CTRL', AltLeft: 'ALT', AltRight: 'ALT', ArrowUp: '↑', ArrowDown: '↓', ArrowLeft: '←', ArrowRight: '→', Enter: 'ENTER', Tab: 'TAB' };
  return special[code] || String(code || '').replace(/^Key/, '').replace(/^Digit/, '');
}

function makeId() {
  return `mapping-${globalThis.crypto?.randomUUID?.() || Date.now().toString(36)}`;
}

function ensureMacroConfig(prefs) {
  const current = prefs.macro;
  if (Array.isArray(current?.mappings)) {
    current.mappings = current.mappings.map((mapping) => ({
      ...mapping,
      jitterMinMs: mapping.jitterMinMs ?? 20,
      jitterMaxMs: mapping.jitterMaxMs ?? 80,
      actions: Array.isArray(mapping.actions) ? mapping.actions : [],
    }));
    return current;
  }
  const mappings = [];
  if (current?.trigger && Array.isArray(current.sequence) && current.sequence.length) {
    const min = Math.max(0, Number(current.delayMinMs) || 50);
    const max = Math.max(min, Number(current.delayMaxMs) || 150);
    mappings.push({
      id: 'migrated-shortcut', enabled: Boolean(current.enabled), trigger: current.trigger,
      actions: current.sequence.slice(0, 12).map((code, index) => ({ code, delayMs: index ? (min + max) / 2 : 0, holdMs: 45 })),
      jitterMinMs: 0, jitterMaxMs: Math.ceil((max - min) / 2),
    });
  }
  prefs.macro = { mappings };
  return prefs.macro;
}

function actionSummary(actions) {
  if (!actions?.length) return t('macro.emptySequence');
  return actions.map((action, index) => {
    const hold = Math.max(0, Math.round(Number(action.holdMs) || 0));
    const delay = Math.max(0, Math.round(Number(action.delayMs) || 0));
    return `${keyName(action.code)}${index ? ` (+${delay}ms)` : ''}${hold > 0 ? ` [${hold}ms]` : ''}`;
  }).join(' → ');
}

export function renderHotkeyPanel({ content, input, getPrefs, save }) {
  const prefs = getPrefs();
  const config = ensureMacroConfig(prefs);

  function render() {
    content.replaceChildren();
    content.append(el('div', t('macro.title'), 'macroTitle'), el('p', t('macro.description'), 'sub'));
    if (!config.mappings.length) content.append(el('p', t('macro.noMappings'), 'macroEmpty'));

    for (const mapping of config.mappings) {
      const card = el('section', null, 'macroMappingCard');
      const heading = el('div', null, 'macroMappingHeading');
      const title = el('strong', `${t('macro.trigger')}: ${mapping.trigger ? keyName(mapping.trigger) : t('macro.unset')}`, 'macroMappingName');
      const remove = el('button', t('macro.removeMapping'), 'macroRemoveBtn');
      remove.type = 'button';
      remove.title = t('macro.removeMapping');
      remove.setAttribute('aria-label', t('macro.removeMapping'));
      remove.innerHTML = '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" aria-hidden="true"><path d="M3 4.5h10M6 4.5v-1h4v1m-5.5 0 .6 8h4.8l.6-8M6.5 6.5v4M9.5 6.5v4"/></svg>';
      remove.onclick = () => {
        input?.cancelMacroCapture?.();
        config.mappings = config.mappings.filter((item) => item.id !== mapping.id);
        save();
        render();
      };
      heading.append(title, remove);
      card.append(heading);
      segmentedField(card, t('macro.enabled'), [['off', t('panel.off')], ['on', t('panel.on')]], mapping.enabled ? 'on' : 'off', (value) => {
        mapping.enabled = value === 'on';
        save();
      });

      const triggerRow = el('div', null, 'macroActionRow');
      const triggerValue = el('span', `${t('macro.trigger')}: ${mapping.trigger ? keyName(mapping.trigger) : t('macro.unset')}`, 'macroValue');
      const triggerButton = el('button', t('macro.recordTrigger'), 'macroButton');
      triggerButton.type = 'button';
      triggerButton.onclick = () => {
        triggerButton.textContent = t('macro.pressKey');
        triggerButton.disabled = true;
        input?.startMacroCapture?.('trigger', (code) => {
          mapping.trigger = code;
          title.textContent = `${t('macro.trigger')}: ${keyName(code)}`;
          triggerValue.textContent = `${t('macro.trigger')}: ${keyName(code)}`;
          triggerButton.textContent = t('macro.recordTrigger');
          triggerButton.disabled = false;
          save();
        });
      };
      triggerRow.append(triggerValue, triggerButton);
      card.append(triggerRow);

      const sequenceRow = el('div', null, 'macroSequenceRow');
      const summary = el('div', actionSummary(mapping.actions), 'macroSequenceSummary');
      const sequenceButton = el('button', t('macro.recordSequence'), 'macroButton');
      sequenceButton.type = 'button';
      const finishButton = el('button', t('macro.finish'), 'macroButton');
      finishButton.type = 'button';
      finishButton.hidden = true;
      sequenceButton.onclick = () => {
        sequenceButton.disabled = true;
        finishButton.hidden = false;
        summary.textContent = t('macro.pressSequence');
        input?.startMacroCapture?.('sequence', (actions) => { summary.textContent = actionSummary(actions); });
      };
      finishButton.onclick = () => {
        const actions = input?.finishMacroCapture?.() || [];
        if (actions.length) { mapping.actions = actions; save(); }
        summary.textContent = actionSummary(mapping.actions);
        sequenceButton.disabled = false;
        finishButton.hidden = true;
      };
      sequenceRow.append(summary, sequenceButton, finishButton);
      card.append(sequenceRow);

      const jitterRow = el('div', null, 'macroDelayRow');
      jitterRow.append(el('span', t('macro.jitter'), 'macroValue'));
      const minJitter = document.createElement('input');
      minJitter.type = 'number'; minJitter.min = '0'; minJitter.max = '500'; minJitter.step = '5'; minJitter.value = String(mapping.jitterMinMs ?? 20);
      minJitter.setAttribute('aria-label', t('macro.jitterMin'));
      const maxJitter = document.createElement('input');
      maxJitter.type = 'number'; maxJitter.min = minJitter.value; maxJitter.max = '500'; maxJitter.step = '5'; maxJitter.value = String(mapping.jitterMaxMs ?? 80);
      maxJitter.setAttribute('aria-label', t('macro.jitterMax'));
      const inputs = el('div', null, 'macroDelayInputs');
      inputs.append(el('span', '±', 'macroDash'), minJitter, el('span', '–', 'macroDash'), maxJitter, el('span', t('macro.ms'), 'macroUnit'));
      jitterRow.append(inputs);
      const persistJitter = () => {
        const min = Math.max(0, Math.min(500, Number(minJitter.value) || 0));
        const max = Math.max(min, Math.min(500, Number(maxJitter.value) || 0));
        mapping.jitterMinMs = min;
        mapping.jitterMaxMs = max;
        minJitter.value = String(min);
        maxJitter.value = String(max);
        maxJitter.min = String(min);
        save();
      };
      minJitter.onchange = persistJitter;
      maxJitter.onchange = persistJitter;
      card.append(jitterRow);
      card.append(el('p', t('macro.timingHint'), 'sub'));
      content.append(card);
    }

    const add = el('button', t('macro.addMapping'), 'panelActionBtn macroAddBtn');
    add.type = 'button';
    add.onclick = () => {
      config.mappings.push({ id: makeId(), enabled: false, trigger: '', actions: [], jitterMinMs: 20, jitterMaxMs: 80 });
      save();
      render();
    };
    content.append(add);
  }

  if (!prefs.macro || !Array.isArray(prefs.macro.mappings)) save();
  render();
}
