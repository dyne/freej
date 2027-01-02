"""Validate frame diagnostics v1 without deriving performance statistics."""
import json
from pathlib import Path
import sys

STAGES = ['setup', 'js_residual', 'native_callback', 'queue_wait', 'queue_work', 'raster',
          'gradient', 'conversion', 'pack', 'filter', 'scale', 'blend', 'writer', 'present',
          'intentional_wait', 'cpu_submit', 'completion', 'sync', 'transfer', 'unobserved']


def require(value, message):
    if not value:
        raise ValueError(message)


def _balances(records):
    require(len(records) >= 2, 'missing records')
    header, summary = records[0], records[-1]
    require(header.get('type') == 'header' and header.get('version') == 1, 'unsupported header')
    require(header.get('unit') == 'ns' and header.get('clock') in ['injected', 'monotonic-steady'], 'unknown clock')
    require(summary.get('type') == 'summary' and summary.get('version') == 1, 'missing summary')
    require(all(r.get('type') in ['frame', 'span'] for r in records[1:-1]), 'unexpected record')
    frames = [r for r in records if r['type'] == 'frame']
    spans = [r for r in records if r['type'] == 'span']
    require([r['id'] for r in frames] == list(range(len(frames))), 'frame IDs')
    require([r['id'] for r in spans] == list(range(1, len(spans) + 1)), 'span IDs')
    total = dict.fromkeys(STAGES, 0)
    for i, frame in enumerate(frames):
        require(frame['end_ns'] >= frame['begin_ns'], 'backwards interval')
        require(frame['elapsed_ns'] == frame['end_ns'] - frame['begin_ns'], 'elapsed mismatch')
        require(set(frame['exclusive_ns']) == set(STAGES) == set(frame['inclusive_ns']), 'stage inventory')
        require(all(type(v) is int and v >= 0 for v in frame['exclusive_ns'].values()), 'invalid exclusive amount')
        require(sum(frame['exclusive_ns'].values()) == frame['elapsed_ns'], 'exclusive reconciliation')
        require(frame['setup'] == (i == 0), 'setup identity')
        if i:
            require(frame['begin_ns'] == frames[i - 1]['end_ns'], 'return interval gap')
        for stage in STAGES:
            total[stage] += frame['exclusive_ns'][stage]
        if not frame.get('detail_complete', True):
            continue
        inclusive = dict.fromkeys(STAGES, 0)
        for span in spans:
            if span['frame'] > frame['id'] or (span['end_frame'] is not None and span['end_frame'] < frame['id']):
                continue
            start = min(frame['end_ns'], max(frame['begin_ns'], span['begin_ns']))
            end = frame['end_ns'] if span['end_ns'] is None else min(frame['end_ns'], max(frame['begin_ns'], span['end_ns']))
            inclusive[span['stage']] += end - start
        require(inclusive == frame['inclusive_ns'], 'inclusive clipping mismatch')
        counts = dict.fromkeys(key for key in frame['counts'] if key != 'overflow')
        counter_overflow = False
        for span in spans:
            if span['frame'] != frame['id']:
                continue
            counter_overflow |= span['counts']['overflow']
            for key in counts:
                value = span['counts'].get(key)
                if value is not None:
                    require(type(value) is int and 0 <= value < 2**64, 'invalid counter value')
                    amount = (counts[key] or 0) + value
                    counter_overflow |= amount >= 2**64
                    counts[key] = min(2**64 - 1, amount)
        counts['overflow'] = counter_overflow
        require(counts == frame['counts'], 'counter reconciliation')
    for span in spans:
        require(0 <= span['parent'] < span['id'] and span['lane'] > 0, 'causal identity')
        require(span['stage'] in STAGES and span['begin_order'] > 0, 'span category/order')
        if span['end_ns'] is not None:
            require(span['end_ns'] >= span['begin_ns'] and span['end_order'] > span['begin_order'] and
                    span['end_frame'] >= span['frame'], 'span completion order')
    require(summary['retained_samples'] == len(frames), 'sample count')
    require(summary['observed_samples'] == len(frames) + summary['dropped_samples'], 'overflow sample reconciliation')
    require(summary['exclusive_ns'] == total, 'summary reconciliation')
    require(summary['incomplete_samples'] == sum(not f['complete'] for f in frames), 'incomplete count')
    require(summary['dropped_spans_in_retained_samples'] == sum(f['dropped_spans'] for f in frames), 'dropped span count')
    require(summary['dropped_spans'] >= summary['dropped_spans_in_retained_samples'], 'overall dropped span count')
    if not summary['dropped_samples']:
        require(frames and frames[-1]['terminal'] and sum(f['terminal'] for f in frames) == 1, 'terminal identity')
    for key in ['gpu_execution_ns', 'gpu_memory_bytes', 'gpu_submit_ns', 'gpu_completion_ns', 'gpu_sync_ns', 'gpu_transfer_bytes']:
        require(summary[key] is None, 'unobserved GPU value must be unknown')
    return dict(header=header, summary=summary, frames=frames, spans=spans)


def validate(path):
    records = [json.loads(line) for line in Path(path).read_text().splitlines()]
    require(len(records) >= 2 and all(type(r) is dict for r in records), 'record objects required')
    header, summary = records[0], records[-1]
    require(header.get('type') == 'header' and header.get('version') == 1, 'unsupported header')
    require(summary.get('type') == 'summary' and summary.get('version') == 1, 'missing summary')
    require(type(header['version']) is int and type(summary['version']) is int, 'invalid version type')
    for key, expected in [('unit', 'ns'), ('residual', 'inclusive-uninstrumented'),
                          ('gradient', 'construction-only-raster-inclusive'),
                          ('counter_coverage', 'observed-operations-only')]:
        require(header.get(key) == expected, 'missing or unknown ' + key + ' classification')
    require(header.get('renderer') in ['unverified', 'cpu-fallback-compiled-out',
            'cpu-fallback-windows-profile', 'cpu-fallback-test'], 'missing or unknown renderer')
    require('async_writer_source_frame' in header and header['async_writer_source_frame'] is None,
            'writer source correlation must be explicitly unknown')
    require(summary.get('termination') in ['return', 'help', 'version', 'missing-script'], 'unknown termination')
    require(type(summary.get('status')) is int, 'process status required')
    def uint(value, label):
        require(type(value) is int and 0 <= value < 2**64, 'invalid ' + label)
    def counters(value):
        legacy = {'allocations', 'bytes', 'misses', 'overflow'}
        require(type(value) is dict and set(value) in (legacy, legacy | {'calls'}), 'counter inventory')
        require(type(value['overflow']) is bool, 'counter overflow flag')
        for key in value.keys() - {'overflow'}:
            if value[key] is not None:
                uint(value[key], key)
    if 'backend_work' in summary:
        work = summary['backend_work']
        expected = 0 if header['renderer'] in ['cpu-fallback-compiled-out', 'cpu-fallback-windows-profile'] else None
        require(type(work) is dict and set(work) == {'draw_passes', 'upload_calls', 'upload_bytes',
                'download_calls', 'download_bytes', 'texture_bytes', 'fallbacks'}, 'backend work inventory')
        if summary.get('backend_scope') == 'retained-live-history':
            live = [r for r in records if r['type'] == 'frame' and 'upload_bytes' in r]
            require(live and summary.get('device_timing') == 'unavailable', 'missing backend observations')
            for key in ('draw_passes', 'upload_calls', 'upload_bytes'):
                for frame in live:
                    uint(frame[key], key)
                require(work[key] == sum(frame[key] for frame in live), 'backend total ' + key)
            require(work['fallbacks'] == sum(f['fallback'] is not None for f in live), 'fallback count')
            require(all(work[k] is None for k in ('download_calls', 'download_bytes', 'texture_bytes')),
                    'unobserved backend claim')
        else:
            require(all(type(value) is type(expected) and value == expected for value in work.values()),
                    'unsupported backend work claim')
    def times(value):
        require(type(value) is dict and set(value) == set(STAGES), 'stage inventory')
        for amount in value.values():
            uint(amount, 'stage amount')
    for key in ['retained_samples', 'observed_samples', 'incomplete_samples', 'dropped_samples',
                'dropped_spans', 'dropped_spans_in_retained_samples']:
        uint(summary.get(key), key)
    times(summary.get('exclusive_ns'))
    require(summary['observed_samples'] >= summary['retained_samples'] >= 1, 'sample bounds')
    require(all(r.get('type') in ['frame', 'span'] for r in records[1:-1]), 'unexpected record type')
    frames = [r for r in records[1:-1] if r['type'] == 'frame']
    spans = [r for r in records[1:-1] if r['type'] == 'span']
    require(len(frames) == summary['retained_samples'], 'retained sample bounds')
    for i, frame in enumerate(frames):
        uint(frame.get('id'), 'frame identity')
        require(frame.get('id') == i, 'frame identity')
        for key in ['begin_ns', 'end_ns', 'elapsed_ns', 'dropped_spans']:
            uint(frame.get(key), key)
        for key in ['setup', 'terminal', 'complete']:
            require(type(frame.get(key)) is bool, 'missing frame classification ' + key)
        require(frame['end_ns'] >= frame['begin_ns'], 'backwards interval')
        times(frame.get('exclusive_ns')); times(frame.get('inclusive_ns')); counters(frame.get('counts'))
    if summary['dropped_samples']:
        require(not any(f['terminal'] for f in frames), 'terminal sample cannot precede dropped suffix')
    else:
        require(summary['dropped_spans'] == summary['dropped_spans_in_retained_samples'], 'overall dropped span reconciliation')
    events, ancestors = [], {}
    def position(frame_id, timestamp):
        require(frame_id < summary['observed_samples'], 'span references an unobserved frame')
        if frame_id < len(frames):
            f = frames[frame_id]
            require(f['begin_ns'] <= timestamp <= f['end_ns'], 'span outside its frame interval')
        else:
            require(timestamp >= frames[-1]['end_ns'], 'dropped-frame span precedes retained prefix')
    for i, span in enumerate(spans, 1):
        uint(span.get('id'), 'span identity')
        require(span.get('id') == i, 'span identity')
        for key in ['parent', 'frame', 'lane', 'begin_ns', 'begin_order']:
            uint(span.get(key), key)
        require(0 <= span['parent'] < i and span['lane'] > 0 and span['begin_order'] > 0, 'span parent/lane/order')
        require(span.get('stage') in STAGES, 'unknown span stage')
        counters(span.get('counts'))
        if span['frame'] < len(frames):
            require(span['counts'].keys() == frames[span['frame']]['counts'].keys(), 'counter schema mismatch')
        if span.get('source_frame') is not None:
            uint(span['source_frame'], 'source frame identity')
        position(span['frame'], span['begin_ns'])
        require(all(k in span for k in ['end_ns', 'end_frame', 'end_order']), 'missing span completion fields')
        end = [span[k] for k in ['end_ns', 'end_frame', 'end_order']]
        require(all(v is None for v in end) or all(v is not None for v in end), 'partial span completion')
        events.append((span['begin_order'], span['begin_ns'], span['frame']))
        if end[0] is not None:
            for value in end:
                uint(value, 'span completion')
            require(span['end_order'] > span['begin_order'] and span['end_ns'] >= span['begin_ns'] and
                    span['end_frame'] >= span['frame'], 'span completion order')
            position(span['end_frame'], span['end_ns'])
            events.append((span['end_order'], span['end_ns'], span['end_frame']))
        if span['parent']:
            parent = spans[span['parent'] - 1]
            require(parent['begin_order'] < span['begin_order'] and parent['frame'] == span['frame'], 'parent admission order/frame')
            require(parent['end_order'] is None or span['begin_order'] < parent['end_order'], 'child began after parent ended')
            ancestors[i] = ancestors[parent['id']] | {parent['id']}
        else:
            ancestors[i] = set()
    events.sort()
    require([e[0] for e in events] == list(range(1, len(events) + 1)), 'event order inventory')
    require(all(a[1] <= b[1] and a[2] <= b[2] for a, b in zip(events, events[1:])), 'event chronology')
    for frame in frames:
        if 'detail_complete' in frame:
            require(type(frame['detail_complete']) is bool and
                    (not frame['dropped_spans'] or not frame['detail_complete']), 'detail coverage')
            if not frame['detail_complete']:
                continue
        relevant = [s for s in spans if s['frame'] <= frame['id'] and
                    (s['end_frame'] is None or s['end_frame'] >= frame['id'])]
        invalid = frame['dropped_spans'] or any(s['end_ns'] is None or s['frame'] != frame['id'] or
            s['end_frame'] != frame['id'] or (s['parent'] and (spans[s['parent']-1]['end_order'] is None or
            spans[s['parent']-1]['end_order'] < s['end_order'])) for s in relevant)
        if invalid:
            require(not frame['complete'], 'incomplete spans marked complete')
            require(frame['exclusive_ns']['unobserved'] == frame['elapsed_ns'], 'missing work must remain unobserved')
            continue
        if not frame['complete']:
            continue  # Invalid observations outside spans are conservatively unknown.
        expected = dict.fromkeys(STAGES, 0)
        boundaries = sorted({frame['begin_ns'], frame['end_ns']} |
                            {s[k] for s in relevant for k in ['begin_ns', 'end_ns']})
        for start, end in zip(boundaries, boundaries[1:]):
            active = [s for s in relevant if s['begin_ns'] <= start and s['end_ns'] >= end]
            leaves = [s for s in active if not any(s['id'] in ancestors[o['id']] for o in active)]
            require(len(leaves) <= 1, 'ambiguous work marked complete')
            stage = leaves[0]['stage'] if leaves else 'setup' if frame['setup'] else 'js_residual'
            expected[stage] += end - start
        require(expected == frame['exclusive_ns'], 'exclusive stage attribution mismatch')
    return _balances(records)


if __name__ == '__main__':
    try:
        result = validate(sys.argv[1])
        print(json.dumps(dict(samples=len(result['frames']), spans=len(result['spans']),
                              dropped_samples=result['summary']['dropped_samples'],
                              status=result['summary']['status'], clock=result['header']['clock'])))
    except (ValueError, KeyError, IndexError) as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
