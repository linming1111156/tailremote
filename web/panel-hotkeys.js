import { t } from './i18n.js';
import { el, segmentedField } from './panel-stream.js';

export function renderHotkeyPanel({ content, input, getPrefs, save }) {
  const prefs = getPrefs();
  prefs.macro ??= { enabled: false, trigger: 'KeyQ', sequence: ['KeyQ', 'KeyR'], delayMinMs: 50, delayMaxMs: 150 };
  const section = el('section', null, 'macroSection');
  section.append(el('div', t('macro.title'), 'macroTitle'), el('p', t('macro.description'), 'sub'));
  segmentedField(
    section,
    t('macro.enabled'),
    [['off', t('panel.off')], ['on', t('panel.on')]],
    prefs.macro.enabled ? 'on' : 'off',
    (value) => { prefs.macro.enabled = value === 'on'; save(); },
  );

  const keyName = (code) => code ? code.replace(/^Key/, '').replace(/^Digit/, '') : t('macro.unset');
  const triggerRow = el('div', null, 'macroActionRow');
  const triggerValue = el('span', t('macro.trigger') + ': ' + keyName(prefs.macro.trigger), 'macroValue');
  const triggerButton = el('button', t('macro.recordTrigger'), 'macroButton');
  triggerButton.type = 'button';
  triggerButton.onclick = () => {
    triggerButton.textContent = t('macro.pressKey');
    triggerButton.disabled = true;
    input?.startMacroCapture?.('trigger', (code) => {
      prefs.macro.trigger = code;
      save();
      triggerValue.textContent = t('macro.trigger') + ': ' + keyName(code);
      triggerButton.textContent = t('macro.recordTrigger');
      triggerButton.disabled = false;
    });
  };
  triggerRow.append(triggerValue, triggerButton);
  section.append(triggerRow);

  const sequenceRow = el('div', null, 'macroActionRow');
  const sequenceValue = el('span', t('macro.sequence') + ': ' + (prefs.macro.sequence || []).map(keyName).join(' + '), 'macroValue');
  const sequenceButton = el('button', t('macro.recordSequence'), 'macroButton');
  sequenceButton.type = 'button';
  const finishButton = el('button', t('macro.finish'), 'macroButton');
  finishButton.type = 'button';
  finishButton.hidden = true;
  sequenceButton.onclick = () => {
    sequenceButton.disabled = true;
    finishButton.hidden = false;
    sequenceValue.textContent = t('macro.sequence') + ': ' + t('macro.pressSequence');
    input?.startMacroCapture?.('sequence', (codes) => {
      sequenceValue.textContent = t('macro.sequence') + ': ' + codes.map(keyName).join(' + ');
    });
  };
  finishButton.onclick = () => {
    const codes = input?.finishMacroCapture?.() || [];
    if (codes.length) { prefs.macro.sequence = codes; save(); }
    sequenceValue.textContent = t('macro.sequence') + ': ' + (prefs.macro.sequence || []).map(keyName).join(' + ');
    sequenceButton.disabled = false;
    finishButton.hidden = true;
  };
  sequenceRow.append(sequenceValue, sequenceButton, finishButton);
  section.append(sequenceRow);

  const delayRow = el('div', null, 'macroDelayRow');
  delayRow.append(el('span', t('macro.delay'), 'macroValue'));
  const minDelay = document.createElement('input');
  minDelay.type = 'number'; minDelay.min = '0'; minDelay.max = '5000'; minDelay.step = '10'; minDelay.value = String(prefs.macro.delayMinMs ?? 50);
  minDelay.setAttribute('aria-label', t('macro.delayMin'));
  const maxDelay = document.createElement('input');
  maxDelay.type = 'number'; maxDelay.min = '0'; maxDelay.max = '5000'; maxDelay.step = '10'; maxDelay.value = String(prefs.macro.delayMaxMs ?? 150);
  maxDelay.setAttribute('aria-label', t('macro.delayMax'));
  const delayInputs = el('div', null, 'macroDelayInputs');
  delayInputs.append(minDelay, el('span', '–', 'macroDash'), maxDelay, el('span', t('macro.ms'), 'macroUnit'));
  delayRow.append(delayInputs);
  const saveDelay = () => {
    const min = Math.max(0, Math.min(5000, Number(minDelay.value) || 0));
    const max = Math.max(min, Math.min(5000, Number(maxDelay.value) || 0));
    prefs.macro.delayMinMs = min;
    prefs.macro.delayMaxMs = max;
    minDelay.value = String(min);
    maxDelay.value = String(max);
    save();
  };
  minDelay.onchange = saveDelay;
  maxDelay.onchange = saveDelay;
  section.append(delayRow);
  content.append(section);
}
