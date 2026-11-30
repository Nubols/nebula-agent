#!/usr/bin/env python3
"""Build a pinned HTTP(S)-only curl locally; never install system packages."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

VERSION = '8.22.0'
SHA256 = 'f7ef3ae8a22e521f289803fe93543eb64c329b58aa73a9e224dfd915a2a5f4f7'
ROOT = Path(__file__).resolve().parent.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=2)
    parser.add_argument('--dependency-prefix', default='')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    for tool in ('cmake', 'pkg-config'):
        if not shutil.which(tool):
            parser.error(f'optional build dependency missing: {tool}; see profiling/README.md')
    base = ROOT / 'profiling/build/slim'
    install = base / 'curl'
    downloads = ROOT / 'profiling/build/downloads'
    downloads.mkdir(parents=True, exist_ok=True)
    archive = downloads / f'curl-{VERSION}.tar.xz'
    if not archive.exists():
        temporary = archive.with_suffix('.partial')
        try:
            with urllib.request.urlopen(f'https://curl.se/download/{archive.name}', timeout=60) as source:
                with temporary.open('wb') as target:
                    shutil.copyfileobj(source, target)
            temporary.replace(archive)
        finally:
            temporary.unlink(missing_ok=True)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise SystemExit(f'curl archive checksum mismatch: {archive}')
    source = downloads / f'curl-{VERSION}'
    if not source.exists():
        with tarfile.open(archive) as bundle:
            # Release members must stay under the expected source directory.
            for member in bundle.getmembers():
                target = (downloads / member.name).resolve()
                if source.resolve() not in target.parents and target != source.resolve():
                    raise SystemExit('unsafe curl archive path')
                if member.issym() or member.islnk():
                    raise SystemExit('unexpected archive link')
            bundle.extractall(downloads)
    options = {
        'CMAKE_BUILD_TYPE': 'MinSizeRel', 'CMAKE_INSTALL_PREFIX': str(install),
        'CMAKE_INSTALL_LIBDIR': 'lib', 'BUILD_SHARED_LIBS': 'ON', 'BUILD_STATIC_LIBS': 'OFF',
        'BUILD_CURL_EXE': 'OFF', 'BUILD_TESTING': 'OFF', 'BUILD_LIBCURL_DOCS': 'OFF',
        'BUILD_MISC_DOCS': 'OFF', 'HTTP_ONLY': 'ON', 'CURL_USE_OPENSSL': 'ON',
        'CURL_USE_GNUTLS': 'OFF', 'CURL_USE_LIBSSH': 'OFF', 'CURL_USE_LIBSSH2': 'OFF',
        'CURL_USE_GSSAPI': 'ON', 'CURL_ENABLE_NTLM': 'ON', 'USE_NGHTTP2': 'ON',
        'USE_LIBIDN2': 'ON', 'CURL_USE_LIBPSL': 'ON', 'CURL_ZLIB': 'ON',
        'CURL_BROTLI': 'ON', 'CURL_ZSTD': 'ON', 'CURL_LTO': 'ON', 'CURL_DROP_UNUSED': 'ON',
        'ENABLE_THREADED_RESOLVER': 'ON', 'ENABLE_IPV6': 'ON',
    }
    if args.dependency_prefix:
        prefix = Path(args.dependency_prefix).resolve()
        options['CMAKE_PREFIX_PATH'] = str(prefix)
        # Extracted distro .pc files contain absolute /usr paths. Override IDN
        # discovery when using local headers with the already installed runtime.
        if (prefix / 'include/idn2.h').exists():
            options['LIBIDN2_INCLUDE_DIR'] = str(prefix / 'include')
            library = subprocess.check_output(['cc', '-print-file-name=libidn2.so.0'], text=True).strip()
            if Path(library).is_file():
                options['LIBIDN2_LIBRARY'] = str(Path(library).resolve())
    build = base / 'curl-build'
    subprocess.run(['cmake', '--fresh', '-S', str(source), '-B', str(build)] +
                   [f'-D{k}={v}' for k, v in options.items()], check=True)
    subprocess.run(['cmake', '--build', str(build), '--parallel', str(args.jobs)], check=True)
    subprocess.run(['cmake', '--install', str(build)], check=True)
    # Do not accept silently missing requested dependencies/features.
    config = install / 'bin/curl-config'
    features = subprocess.check_output([str(config), '--features'], text=True).split()
    protocols = subprocess.check_output([str(config), '--protocols'], text=True).split()
    required = {'SSL', 'HTTP2', 'HTTPS-proxy', 'IPv6', 'AsynchDNS', 'IDN', 'PSL',
                'SPNEGO', 'NTLM', 'libz', 'brotli', 'zstd'}
    if required - set(features) or set(protocols) != {'HTTP', 'HTTPS'}:
        raise SystemExit(f'slim curl feature check failed: features={features}, protocols={protocols}')
    manifest = {'version': VERSION, 'source_sha256': SHA256, 'options': options,
                'features': features, 'protocols': protocols,
                'library_sha256': hashlib.sha256((install / 'lib/libcurl.so.4').read_bytes()).hexdigest(),
                'compiler': subprocess.check_output(['cc', '--version'], text=True).splitlines()[0]}
    (install / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    (install / '.ready').touch()


if __name__ == '__main__':
    main()
