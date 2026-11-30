// Optional validation with xterm's real reflow/viewport implementation.
// Usage: bun tests/replay_terminal.cjs <recording.json> <headless-package-path>
const fs = require('fs');
const { Terminal } = require(process.argv[3]);
const data = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
const terminal = new Terminal({ cols: 100, rows: 24, scrollback: 10000, allowProposedApi: true });
(async () => {
  let liveChecks = 0;
  let resized = false;
  for (const event of data.events) {
    if (event.resize) { terminal.resize(...event.resize); resized = true; }
    else {
      await new Promise(resolve => terminal.write(event.output, resolve));
      // A resize may occur between generation and delivery of one frame. The
      // next complete frame must repair the viewport; no stale relative cursor
      // movement or autowrapped fragments may survive into subsequent frames.
      if (!resized && terminal.buffer.active.type === 'alternate' && event.output.includes('\x1b[?2026l')) {
        const active = terminal.buffer.active;
        let shown = '';
        let response = false;
        for (let i = 0; i < active.length; ++i) {
          const row = active.getLine(i).translateToString(true);
          if (row.startsWith('> Rapid resize')) { response = true; continue; }
          if (row.startsWith('RAPID_BEGIN') || /^word\d/.test(row)) response = true;
          if (response && row && !row.startsWith('>') && !row.includes('Thinking')) shown += row;
        }
        if (shown && !data.text.includes(shown)) throw new Error('Corrupt live viewport: ' + shown);
        if (shown) ++liveChecks;
      }
      resized = false;
    }
  }
  const buffer = terminal.buffer.active;
  let text = '';
  for (let i = 0; i < buffer.length; ++i) {
    const nextWrapped = buffer.getLine(i + 1)?.isWrapped;
    text += buffer.getLine(i).translateToString(!nextWrapped) + (nextWrapped ? '' : '\n');
  }
  if (text.split(data.text).length !== 2) {
    console.error(text);
    process.exitCode = 1;
  } else {
    if (liveChecks < 5) throw new Error('Insufficient live viewport coverage: ' + liveChecks);
    console.log('PASS: xterm validates ' + liveChecks + ' live viewports and final scrollback exactly once');
  }
  terminal.dispose();
})();
