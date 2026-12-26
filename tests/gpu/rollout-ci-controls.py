"""Reject absent, skipped and failed CI coverage even with optimized Python."""
import importlib.util
from pathlib import Path
import tempfile

spec = importlib.util.spec_from_file_location('rollout_ci', Path(__file__).with_name('rollout-ci.py'))
ci = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ci)
with tempfile.TemporaryDirectory(prefix='gpu-ci-controls-') as tmp:
    xml = Path(tmp) / 'tests.xml'
    for data, valid in (('<testsuite><testcase name="required" status="run"/></testsuite>', True),
                        ('<testsuite/>', False),
                        ('<testsuite><testcase name="other" status="run"/></testsuite>', False),
                        ('<testsuite><testcase name="required" status="notrun"/></testsuite>', False),
                        ('<testsuite><testcase name="required"/></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run" disabled="true"/></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run"><disabled/></testcase></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run"><skipped/></testcase></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run"><failure/></testcase></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run"><error/></testcase></testsuite>', False),
                        ('<testsuite disabled="1"><testcase name="required" status="run"/></testsuite>', False),
                        ('<testsuite errors="1"><testcase name="required" status="run"/></testsuite>', False),
                        ('<testsuite tests="0"><testcase name="required" status="run"/></testsuite>', False),
                        ('<testsuite><testcase name="required" status="run"/><testcase name="required" status="run"/></testsuite>', False)):
        xml.write_text(data)
        try:
            ci.executed(xml, {'required'})
        except RuntimeError:
            if valid: raise
        else:
            if not valid: raise RuntimeError('invalid CI coverage accepted')
    parent = Path(tmp) / 'new-picture-parent'
    before = ci.run_directories(parent)
    parent.mkdir()
    (parent / 'latest.json').write_text('{}')
    (parent / 'run-new').mkdir()
    if ci.run_directories(parent) - before != {parent / 'run-new'}:
        raise RuntimeError('metadata file counted as a fresh run directory')
print('15 executed-coverage controls passed')
