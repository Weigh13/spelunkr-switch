// My channels (PC / Switch): programs you kept from "What you're watching", played back to back
// on channels of your own. Appended after glue.js, so glue's functions are already defined: the
// few the tuner and the guide call are wrapped here - a "my-" channel answers from MINE, every
// other channel goes to glue as before. (Functions only, plus MINE; nothing runs on load.)
//
// No timetable: a channel loops its programs while you watch it and carries on where you left it
// when you come back. The app keeps the place; MINE gives each channel startItem (the program it's
// on) and startMs (when that program "began", so now - startMs is how far into it you are).

var MINE = [];

function setMine(text) {
  var list = JSON.parse(text || '[]');
  MINE = list.filter(function (c) { return c && c.items && c.items.length; });
  if (typeof dayRows !== 'undefined') for (var k in dayRows) if (k.indexOf('my-') === 0) delete dayRows[k];
  return true;
}
function mineCh(id) {
  id = String(id || '').split('@')[0];          // (the player asks for "my-<n>@<visit>")
  for (var i = 0; i < MINE.length; i++) if (MINE[i].id === id) return MINE[i];
  return null;
}
function mineLen(it) { return Math.max(5000, it.lengthMs | 0); }
function mineRow(m, i, t, n) {
  var it = m.items[i];
  return { key: m.id + ':' + n + ':' + i, type: 'tape', startMs: t, lengthMs: mineLen(it), inMs: 0,
           tape: { id: it.archiveId || '', url: it.url || '', key: it.key || '', title: it.title || 'Untitled',
                   year: it.year || '', fileStartMs: it.fileMs || 0, moov: it.moov || 0 } };
}

// Rows (glue's own shape) covering [fromMs, toMs): forward from the program it's on, and back
// round the loop for the hours before.
function mineRows(m, fromMs, toMs) {
  var n = m.items.length, i0 = ((m.startItem | 0) % n + n) % n, t0 = +m.startMs || Date.now();
  var rows = [], i = i0, t = t0, step = 0;
  while (t > fromMs && step < 4000) {               // back
    i = (i + n - 1) % n; t -= mineLen(m.items[i]); step++;
    if (t + mineLen(m.items[i]) > fromMs) rows.unshift(mineRow(m, i, t, -step));
  }
  i = i0; t = t0; step = 0;
  while (t < toMs && step < 4000) {                 // on
    if (t + mineLen(m.items[i]) > fromMs) rows.push(mineRow(m, i, t, step));
    t += mineLen(m.items[i]); i = (i + 1) % n; step++;
  }
  return rows;
}

var glueChannel = channel;
channel = function (id) {
  var m = mineCh(id);
  return m ? { id: m.id, dial: m.dial, name: m.name, color: m.color, description: m.description || '' } : glueChannel(id);
};

var glueManifestsFor = manifestsFor;
manifestsFor = function (id) { return mineCh(id) ? '[]' : glueManifestsFor(id); };

var glueLoadChannel = loadChannel;
loadChannel = function (id) {
  var m = mineCh(id);
  if (!m) return glueLoadChannel(id);
  var at = nowMs || Date.now();
  dayRows[id] = mineRows(m, at - 6 * 3600000, at + 30 * 3600000);
  return true;
};

var glueGuideRow = guideRow;
guideRow = function (id, atMs) {
  if (mineCh(id) && !dayRows[id]) loadChannel(id);
  return glueGuideRow(id, atMs);
};

var glueChannelsLines = channelsLines;
channelsLines = function () {
  var out = glueChannelsLines();
  MINE.forEach(function (c) { out += [c.id, c.dial, esc(c.name), c.color || '#2A3580', esc(c.description || '')].join('\t') + '\n'; });
  return out;
};

if (typeof guideDump === 'function') {          // (the guide worker's engine has guide.js too)
  var glueGuideDump = guideDump;
  guideDump = function (fromMs, toMs) {
    var out = glueGuideDump(fromMs, toMs);
    var at = nowMs || Date.now();                 // (a few hours either side: short programs make many rows)
    MINE.forEach(function (m) {
      mineRows(m, Math.max(fromMs, at - 3 * 3600000), Math.min(toMs, at + 12 * 3600000)).slice(0, 400).forEach(function (r) {
        out += [m.id, r.startMs, r.lengthMs, esc(r.tape.title), esc(r.tape.year)].join('\t') + '\n';
      });
    });
    return out;
  };
}
