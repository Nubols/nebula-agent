#!/usr/bin/env python3
"""Real runtime: new/edited/deleted hooks and independent project scopes."""
import http.server, json, os, socket, subprocess, sys, tempfile, threading, time
from pathlib import Path
import urllib.request, urllib.error
binary = str(Path(sys.argv[1]).resolve())
seen = []
lock = threading.Lock()
class Provider(http.server.BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        last = next((m.get('content','') for m in reversed(body['messages']) if m['role']=='user'),'')
        with lock: seen.append(last.rsplit("Prompt:\n",1)[-1])
        self.send_response(200); self.send_header('Content-Type','text/event-stream'); self.end_headers()
        self.wfile.write(b'data: {"choices":[{"delta":{"content":"OK"}}]}\n\ndata: [DONE]\n\n')
provider = http.server.ThreadingHTTPServer(('127.0.0.1',0),Provider)
threading.Thread(target=provider.serve_forever,daemon=True).start()
def wait(predicate,message,seconds=12):
    until = time.monotonic()+seconds
    while time.monotonic()<until:
        if predicate(): return
        time.sleep(.05)
    raise AssertionError(message)
def count(text):
    with lock: return seen.count(text)
try:
    with tempfile.TemporaryDirectory(prefix='nubols-hooks-reload-') as directory:
        root=Path(directory); state=root/'state'; (state/'chats').mkdir(parents=True)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
        (state/'config.json').write_text(json.dumps(dict(port=port,http_token='hooks-test',provider='openai',
            url=f'http://127.0.0.1:{provider.server_port}/v1/chat/completions',model='fixture',api_key='fixture',auto_summarize=False)))
        env={k:v for k,v in os.environ.items() if not k.startswith('NUBOLS_')}; env['HOME']=directory
        base=f'http://127.0.0.1:{port}'
        def request(path,body=None,method=None):
            req=urllib.request.Request(base+path,data=None if body is None else json.dumps(body).encode(),method=method,
                headers={'Authorization':'Bearer hooks-test','Content-Type':'application/json'})
            try:
                with urllib.request.urlopen(req,timeout=5) as response: return response.status,response.read()
            except urllib.error.HTTPError as error: return error.code,error.read()
        with (root/'runtime.log').open('w') as log:
            process=subprocess.Popen([binary,'--serve','--workspace',directory,'--nubols-dir',str(state)],env=env,stdout=log,stderr=log)
            try:
                def ready():
                    try: return request('/health/ready')[0]==200
                    except OSError: return False
                wait(lambda: process.poll() is not None or ready(), 'runtime readiness')
                assert process.poll() is None
                for name in ('one','two'):
                    project=root/name; (project/'.nubols').mkdir(parents=True); (project/'watch').mkdir(); (project/'.nubols/agents').mkdir()
                    (project/'.nubols/agents/hook-runner.md').write_text('---\nhooks:\n  - shared\n---\nproject '+name)
                    (state/f'chats/{name}.json').write_text('[]')
                    assert request(f'/chat/{name}/cwd',{'path':str(project)},'PUT')[0]==200
                    assert request(f'/chat/{name}/agent',{'agent':'hook-runner'},'PUT')[0]==200
                def hooks(name,entries):
                    (root/name/'.nubols/hooks.json').write_text(json.dumps({'hooks':entries}))
                def webhook(prompt,path='/dynamic'):
                    return dict(name='shared',event='webhook',path=path,prompt=prompt)
                # Routes are registered before startup; newly configured paths work without mutation.
                hooks('one',[webhook('ONE')]); hooks('two',[webhook('TWO')])
                assert request('/dynamic',{})[0]==200
                wait(lambda: count('ONE')==1 and count('TWO')==1,'separate same-name webhook targets')
                time.sleep(.2); assert count('ONE')==count('TWO')==1,seen
                hooks('one',[webhook('EDITED','/changed')]); hooks('two',[])
                assert request('/dynamic',{})[0]==404
                assert request('/changed',{})[0]==200
                wait(lambda: count('EDITED')==1,'edited webhook prompt')
                # Existing worker notices new relative watches after empty startup config.
                hooks('one',[dict(name='shared',event='file',path='watch',prompt='FILE_ONE')])
                hooks('two',[dict(name='shared',event='file',path='watch',prompt='FILE_TWO')])
                time.sleep(2.2)
                (root/'one/watch/change').write_text('change')
                wait(lambda: count('FILE_ONE')>0,'relative project file watch')
                assert count('FILE_TWO')==0,seen
                hooks('one',[]); time.sleep(2.2)
                previous=count('FILE_ONE'); (root/'one/watch/removed').write_text('removed'); time.sleep(1.3)
                assert count('FILE_ONE')==previous,'removed watch still fired'
                hooks('two',[dict(name='shared',event='cron',every='2s',prompt='CRON_OLD')])
                wait(lambda: count('CRON_OLD')>0,'new cron source')
                hooks('two',[dict(name='shared',event='cron',every='2s',prompt='CRON_NEW')])
                wait(lambda: count('CRON_NEW')>0,'cron prompt reload')
                hooks('two',[]); time.sleep(2.2); old=count('CRON_NEW'); time.sleep(2.3)
                assert count('CRON_NEW')==old,'removed cron still fired'
            except BaseException:
                print("Requests:",seen)
                print((root/"runtime.log").read_text()[-7000:])
                raise
            finally:
                process.terminate()
                try: process.wait(timeout=6)
                except subprocess.TimeoutExpired: process.kill(); process.wait(); raise AssertionError('source shutdown hung')
                if process.returncode != 0: print((root/'runtime.log').read_text()[-5000:])
finally:
    provider.shutdown(); provider.server_close()
print('PASS: live hook routes, project isolation, relative watches, cron edits/deletion and shutdown')
