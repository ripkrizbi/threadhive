"""Run #13's unchanged regression on an integration overlay with managed cJSON."""
from pathlib import Path
import subprocess
import sys
import tempfile

repo, sdk = (Path(arg).resolve() for arg in sys.argv[1:])
project = repo / 'examples/basic_thread_border_router'
with tempfile.TemporaryDirectory() as root:
    components = Path(root) / 'components'
    (components / 'json').mkdir(parents=True)
    (components / 'json/cJSON').symlink_to(project / 'managed_components/espressif__cjson/cJSON')
    (components / 'openthread').symlink_to(sdk / 'components/openthread')
    subprocess.run([sys.executable, repo / 'tests/test_dataset_guards.py', root], check=True)
