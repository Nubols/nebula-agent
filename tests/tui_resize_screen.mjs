const { Terminal } = await import(process.argv[2]);
import readline from 'node:readline';
const term = new Terminal({cols:100, rows:30, scrollback:10000, allowProposedApi:true});
const rl = readline.createInterface({input:process.stdin});
for await (const line of rl) {
  const cmd = JSON.parse(line);
  if (cmd.text !== undefined) await new Promise(resolve => term.write(cmd.text, resolve));
  if (cmd.cols) term.resize(cmd.cols, cmd.rows || 30);
  const buffer = term.buffer.active;
  const lines = [];
  for(let i=0;i<buffer.length;i++) {
    const row = buffer.getLine(i);
    lines.push({text:row.translateToString(true), wrapped:row.isWrapped});
  }
  process.stdout.write(JSON.stringify({lines, x:buffer.cursorX, y:buffer.cursorY, base:buffer.baseY})+'\n');
}
