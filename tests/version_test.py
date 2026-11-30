#!/usr/bin/env python3
"""Release source, source-archive fallback, and relocated binary discovery."""
import json, os, shutil, subprocess, sys, tempfile
from pathlib import Path
root=Path(__file__).resolve().parent.parent
binary=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="nebula-version-") as directory:
    folder=Path(directory)
    relocated=folder/"nebula"
    shutil.copy2(binary,relocated)
    environment={key:value for key,value in os.environ.items() if not key.startswith("NEBULA_")}
    environment.update(HOME=str(folder),NEBULA_RUNTIME_METADATA='{"secret":"DO_NOT_PRINT"}')
    info=json.loads(subprocess.check_output([relocated,"--version"],cwd=folder,env=environment,text=True))
    assert info["version"]== (root/"VERSION").read_text().strip()
    assert info["installation"]["executable"]==str(relocated)
    assert info["installation"]["directory"]==str(folder)
    assert isinstance(info["build"]["dirty"],bool)
    assert "DO_NOT_PRINT" not in json.dumps(info)
    assert not (folder/".nebula").exists(), "version must not initialize user state"
    script=root/"scripts/build-version.sh"
    target=folder/"generated.hpp"
    (folder/"VERSION").write_text("0.2.0-rc.1\n")
    subprocess.run(["sh",script,target],cwd=folder,check=True)
    header=target.read_text()
    assert '"0.2.0-rc.1"' in header and '"unknown"' in header
    modified=target.stat().st_mtime_ns
    subprocess.run(["sh",script,target],cwd=folder,check=True)
    assert target.stat().st_mtime_ns==modified,"unchanged metadata avoids recompilation"
    (folder/"VERSION").write_text("broken\n")
    result=subprocess.run(["sh",script,target],cwd=folder,stderr=subprocess.PIPE,text=True)
    assert result.returncode!=0 and target.read_text()==header
    (folder/"VERSION").write_text("0.2.0-rc.1\n")
    exported=dict(environment,NEBULA_SOURCE_REVISION="a"*40,NEBULA_SOURCE_DIRTY="false")
    subprocess.run(["sh",script,target],cwd=folder,env=exported,check=True)
    exported_header=target.read_text()
    assert '"'+"a"*40+'"' in exported_header and 'NEBULA_BUILD_DIRTY false' in exported_header
    for key,value in [("NEBULA_SOURCE_REVISION","invalid"),
                      ("NEBULA_SOURCE_REVISION","a"*40+"\n#define injected true"),
                      ("NEBULA_SOURCE_DIRTY","not-a-boolean")]:
        invalid=dict(exported); invalid[key]=value
        result=subprocess.run(["sh",script,target],cwd=folder,env=invalid,stderr=subprocess.PIPE,text=True)
        assert result.returncode!=0 and target.read_text()==exported_header
print("PASS: release version, relocated executable, lazy startup, source archives, stable generation and invalid versions")
