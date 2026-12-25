"""Check that the local mDNS component is the registry release plus our one patch.

With a build directory, also check that the firmware was compiled from it.
Usage: test_mdns_patch.py [build directory]
"""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[2]
component = repo / 'examples/basic_thread_border_router/components/espressif__mdns'
patch = repo / 'patches/espressif__mdns-1.16.1-known-answers.patch'
# CHECKSUMS.json of espressif/mdns 1.16.1, as published in the component registry.
MANIFEST = '71ca9b2193e770de0c11ad84b3d180c57c67ada86ea41c73325044f346224d36'

manifest = (component / 'CHECKSUMS.json').read_bytes()
assert hashlib.sha256(manifest).hexdigest() == MANIFEST, 'component manifest changed'
with tempfile.TemporaryDirectory() as tmp:
    original = Path(tmp) / 'mdns'
    shutil.copytree(component, original)
    subprocess.run(['patch', '--batch', '--reverse', '--fuzz=0', '-p1', '-s', '-i', patch], cwd=original, check=True)
    files = {entry['path']: entry['hash'] for entry in json.loads(manifest)['files']}
    present = {str(p.relative_to(original)) for p in original.rglob('*') if p.is_file()}
    assert present == set(files) | {'CHECKSUMS.json'}, present ^ set(files)
    for name, digest in files.items():
        assert hashlib.sha256((original / name).read_bytes()).hexdigest() == digest, name
print('PASS local mDNS is registry 1.16.1 plus the known-answer patch')

if len(sys.argv) > 1:
    commands = json.loads((Path(sys.argv[1]) / 'compile_commands.json').read_text())
    sources = [Path(c['file']) for c in commands if Path(c['file']).name == 'mdns_cache.c']
    assert sources == [component / 'mdns_cache.c'], sources
    print('PASS firmware compiled from the local mDNS')
