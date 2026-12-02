#!/usr/bin/env python3
"""Real HTTP persistence faults; preload injection is confined to temporary fixtures."""
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

SHIM = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int selected(const char *path, const char *operation) {
    const char *scope = getenv("NUBOLS_TEST_FAULT_SCOPE");
    const char *marker = getenv("NUBOLS_TEST_FAULT_MARKER");
    if (!scope || !marker || !path || strncmp(path, scope, strlen(scope))) return 0;
    char mode[32] = {0};
    int fd = open(marker, O_RDONLY);
    if (fd < 0) return 0;
    read(fd, mode, sizeof(mode)-1); close(fd);
    return strcmp(mode, operation) == 0;
}
static int selected_fd(int fd, const char *operation) {
    char link[64], path[4096];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, path, sizeof(path)-1);
    if (n < 0) return 0;
    path[n] = 0;
    return selected(path, operation);
}
ssize_t write(int fd, const void *buf, size_t count) {
    if (selected_fd(fd, "write")) { errno = ENOSPC; return -1; }
    return ((ssize_t (*)(int,const void*,size_t))dlsym(RTLD_NEXT,"write"))(fd,buf,count);
}
int fsync(int fd) {
    if (selected_fd(fd, "fsync")) { errno = EIO; return -1; }
    return ((int (*)(int))dlsym(RTLD_NEXT,"fsync"))(fd);
}
int rename(const char *from, const char *to) {
    if (selected(to, "rename")) { errno = EIO; return -1; }
    return ((int (*)(const char*,const char*))dlsym(RTLD_NEXT,"rename"))(from,to);
}
"""

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix="nubols-storage-fault-") as directory:
    root = Path(directory)
    state = root / "state"; state.mkdir()
    source = root / "fault.c"; source.write_text(SHIM)
    shim = root / "fault.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror", str(source), "-ldl", "-o", str(shim)], check=True)
    marker = root / "fault-mode"
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0)); port = sock.getsockname()[1]
    (state / "config.json").write_text(json.dumps({"port":port,"http_token":"fault-test"}))
    env = {key:value for key,value in os.environ.items() if not key.startswith("NUBOLS_")}
    env.update(HOME=directory, LD_PRELOAD=str(shim), NUBOLS_TEST_FAULT_SCOPE=str(state), NUBOLS_TEST_FAULT_MARKER=str(marker))
    def request(path, body=None):
        connection = http.client.HTTPConnection("127.0.0.1",port,timeout=5)
        try:
            connection.request("GET" if body is None else "PUT", path,
                None if body is None else json.dumps(body),
                {"Authorization":"Bearer fault-test", "Content-Type":"application/json"})
            response = connection.getresponse()
            return response.status, json.loads(response.read())
        finally:
            connection.close()
    with (root / "runtime.log").open("w") as log:
        process = subprocess.Popen([binary,"--serve","--workspace",directory,"--nubols-dir",str(state)],env=env,stdout=log,stderr=log)
        try:
            for _ in range(100):
                try:
                    if request("/health/ready")[0] == 200: break
                except OSError: pass
                assert process.poll() is None, "runtime exited at startup"
                time.sleep(.05)
            else: raise AssertionError("runtime did not become ready")
            path = "/configuration/documents/rules/fault"
            assert request(path,{"content":"Original","expected_revision":"missing"})[0] == 200
            for fault in ("write","fsync","rename"):
                before = request(path)[1]
                marker.write_text(fault)
                status, result = request(path,{"content":"Uncommitted " + fault,"expected_revision":before["revision"]})
                marker.unlink()
                assert status == 500, (fault,status,result)
                after = request(path)[1]
                assert after["content"] == before["content"] and after["revision"] == before["revision"], (fault,after)
                assert not list(state.rglob("*.tmp*")), "failed write left temporary files"
                assert request(path,{"content":"Recovered " + fault,"expected_revision":after["revision"]})[0] == 200
            entry = "/configuration/entries/hooks/fault"
            hook_path = "/capabilities/hooks/fault"
            assert request(hook_path,{"event":"webhook","path":"/fault","prompt":"Original","expected_revision":"missing"})[0] == 201
            for fault in ("write","fsync","rename"):
                before = request(entry)[1]
                marker.write_text(fault)
                status,result = request(hook_path,{"prompt":"Uncommitted","expected_revision":before["revision"]})
                marker.unlink()
                assert status == 500,(fault,status,result)
                after = request(entry)[1]
                assert after["revision"] == before["revision"] and after["value"] == before["value"],(fault,after)
                assert not list(state.rglob("*.tmp*")),"failed JSON write left temporary files"
                assert request(hook_path,{"prompt":"Recovered " + fault,"expected_revision":after["revision"]})[0] == 200
            print("PASS: ENOSPC/write, EIO/fsync and rename faults report failure, preserve text/JSON revisions and recover")
        finally:
            marker.unlink(missing_ok=True)
            process.terminate()
            try: process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill(); process.wait()
