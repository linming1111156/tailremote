import { api } from './api.js';

export function findSelectedCandidatePair(stats) {
  if (!stats) return null;
  let selectedPairId = null;
  let fallbackPair = null;
  for (const r of stats.values()) {
    if (r.type === 'transport' && r.selectedCandidatePairId) {
      selectedPairId = r.selectedCandidatePairId;
    } else if (r.type === 'candidate-pair' && (r.selected || (!fallbackPair && r.nominated && r.state === 'succeeded'))) {
      fallbackPair = r;
    }
  }
  return (selectedPairId && stats.get?.(selectedPairId)) || fallbackPair;
}

export function summarizeRtcStats(stats) {
  if (!stats) return null;
  let rxBytes = 0;
  let decFrames = 0;
  let selectedPairId = null;
  let bestPair = null;
  let bestRank = -1;
  const local = new Set();
  const remote = new Set();
  const pairRank = (p) => {
    if (p.selected) return 6;
    if (p.nominated && p.state === 'succeeded') return 5;
    if (p.state === 'succeeded') return 4;
    if (p.nominated) return 3;
    if (p.state === 'in-progress') return 2;
    if (p.state === 'failed') return 1;
    return 0;
  };
  for (const r of stats.values()) {
    if (r.type === 'inbound-rtp' && (r.kind === 'video' || r.mediaType === 'video')) {
      rxBytes = Number(r.bytesReceived || 0);
      decFrames = Number(r.framesDecoded || 0);
    } else if (r.type === 'transport' && r.selectedCandidatePairId) {
      selectedPairId = r.selectedCandidatePairId;
    } else if (r.type === 'candidate-pair') {
      const rank = pairRank(r);
      if (rank > bestRank) {
        bestRank = rank;
        bestPair = r;
      }
    } else if (r.type === 'local-candidate') {
      local.add(`${r.candidateType || '?'}/${r.protocol || '?'}`);
    } else if (r.type === 'remote-candidate') {
      remote.add(`${r.candidateType || '?'}/${r.protocol || '?'}`);
    }
  }
  const pair = (selectedPairId && stats.get?.(selectedPairId)) || bestPair;
  let pairStr = 'none';
  if (pair) {
    const lc = pair.localCandidateId ? stats.get?.(pair.localCandidateId) : null;
    const rc = pair.remoteCandidateId ? stats.get?.(pair.remoteCandidateId) : null;
    const proto = lc?.protocol || rc?.protocol || '?';
    pairStr = `${pair.state || 'unknown'}(${lc?.candidateType || '?'}->${rc?.candidateType || '?'},${proto})`;
  }
  return [
    `rxBytes=${rxBytes}`,
    `decFrames=${decFrames}`,
    `pair=${pairStr}`,
    `local=${local.size ? [...local].join('+') : 'none'}`,
    `remote=${remote.size ? [...remote].join('+') : 'none'}`,
  ].join(', ');
}

export async function readInboundVideoDiag(pc, onStats) {
  try {
    const stats = await pc.getStats();
    onStats?.(stats, pc);
    for (const report of stats.values()) {
      if (report.type === 'inbound-rtp' && (report.kind === 'video' || report.mediaType === 'video')) {
        const codec = report.codecId ? stats.get?.(report.codecId)?.mimeType || '' : '';
        return {
          framesDecoded: typeof report.framesDecoded === 'number' ? report.framesDecoded : null,
          framesReceived: Number(report.framesReceived || 0),
          packetsReceived: Number(report.packetsReceived || 0),
          packetsLost: Number(report.packetsLost || 0),
          codec,
        };
      }
    }
  } catch {}
  return null;
}

export function viewerQualityFields(report, previous, video, dpr) {
  const fields = {};
  const { width, height } = video.getBoundingClientRect();
  fields.cssSize = width.toFixed(1) + 'x' + height.toFixed(1);
  fields.dpr = dpr;
  if (video.videoWidth && video.videoHeight) {
    fields.decodedSize = video.videoWidth + 'x' + video.videoHeight;
    fields.effectiveScale = +(dpr * Math.min(width / video.videoWidth, height / video.videoHeight)).toFixed(3);
  }
  if (!report) return fields;
  for (const r of report.values()) {
    if (r.type !== 'inbound-rtp' || (r.kind || r.mediaType) !== 'video') continue;
    const codec = report.get(r.codecId);
    fields.viewerCodec = codec?.mimeType;
    fields.viewerCodecParameters = codec?.sdpFmtpLine;
    for (const key of ['packetsLost', 'packetsReceived', 'pliCount', 'nackCount', 'keyFramesDecoded']) {
      fields[key] = r[key];
    }
    const prev = previous?.get(r.id);
    if (prev && prev.ssrc === r.ssrc && r.timestamp > prev.timestamp) {
      const bytes = r.bytesReceived - prev.bytesReceived;
      if (bytes >= 0) fields.receiveBitrateBps = Math.round(bytes * 8000 / (r.timestamp - prev.timestamp));
      const frames = r.framesDecoded - prev.framesDecoded;
      const qp = r.qpSum - prev.qpSum;
      if (frames > 0 && qp >= 0) fields.averageQp = +(qp / frames).toFixed(2);
    }
    break;
  }
  return fields;
}

function qualitySummary(row, viewer) {
  const hostKeys = ['displayId', 'sourceWidth', 'sourceHeight', 'width', 'height', 'codec',
    'codecProfile', 'codecLevel', 'codecParameters', 'targetBitrateBps', 'outputBitrateBps', 'encoderBitrateBps', 'quality',
    'tailVisionMode', 'fallbackReason', 'settleRefinements', 'settleStopReason', 'encoder'];
  const fields = Object.fromEntries(hostKeys.map(key => [key, row?.[key]]));
  return Object.entries({ ...fields, ...viewer }).filter(([, value]) => value != null)
    .map(([key, value]) => key + '=' + value).join(', ');
}

export async function readQualitySummary(current, recent, video) {
  const statusRequest = api('/api/status').catch(() => null);
  let previous = recent?.previous ?? recent?.report;
  if (!previous) {
    previous = await current.pc.getStats().catch(() => null);
    if (previous) await new Promise(resolve => setTimeout(resolve, 250));
  }
  const report = await current.pc.getStats().catch(() => null);
  const viewer = viewerQualityFields(report, previous, video, window.devicePixelRatio);
  const row = (await statusRequest)?.sessions?.find(s => s.id === current.id);
  return qualitySummary(row, viewer);
}
