// PC/Switch guide helpers, evaluated before glue.js in the guide worker's engine.
// They read the same spelunkr files as the 3DS guide: timetable.json's "guide"
// map (UTC day -> timetable/guide/<day>-<hash>.json), staged with glue's stage().
// (Functions only; they use glue's globals - timetable, guides, dayKey, esc - at call time.)

// The guide files to have loaded around nowMs: today's, plus yesterday's in the
// early UTC hours (programs that started before midnight) or tomorrow's later on.
function guidePaths(nowMs) {
  if (!timetable || !timetable.guide) return '[]';
  var hour = new Date(nowMs).getUTCHours();
  var days = hour < 6 ? [-1, 0] : [0, 1];
  var out = [];
  days.forEach(function (d) {
    var p = timetable.guide[dayKey(nowMs + d * 86400000)];
    if (p && out.indexOf(p) < 0) out.push(p);
  });
  return JSON.stringify(out);
}

function guideHave(path) { return guides[path] ? 'yes' : ''; }

// Every program overlapping [fromMs, toMs), one per line:
// channelId<TAB>startMs<TAB>lengthMs<TAB>title<TAB>year
function guideDump(fromMs, toMs) {
  var out = [], seen = {};
  Object.keys(guides).forEach(function (p) {
    var ch = guides[p].channels || {};
    Object.keys(ch).forEach(function (id) {
      (ch[id] || []).forEach(function (e) {
        if (e.startMs + e.lengthMs <= fromMs || e.startMs >= toMs) return;
        var k = id + '@' + e.startMs;
        if (seen[k]) return;
        seen[k] = 1;
        out.push([id, e.startMs, e.lengthMs, esc(e.title || ''), esc(e.year || '')].join('\t'));
      });
    });
  });
  return out.join('\n') + '\n';
}
