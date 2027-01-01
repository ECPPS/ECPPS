"""Verify source-language scopes using the built compiler."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
statements = {
    'if statement': 'if (__ice_ast) return 0;',
    'while statement': 'while (__ice_ast) {}',
    'for statement': 'for (int i = 0; __ice_ast; i = i + 1) {}',
    'return statement': 'return __ice_ast;',
    'initializer': 'int x = __ice_ast;',
    'function call': 'foo(__ice_ast);',
    'right operand of': 'return 1 + __ice_ast;',
}
with tempfile.TemporaryDirectory() as folder:
    source = Path(folder) / 'scope.cpp'
    for label, statement in statements.items():
        source.write_text('int main() { ' + statement + ' return 0; }')
        result = subprocess.run([compiler, '/ice-trace:full', source.name], cwd=folder,
                                capture_output=True, timeout=20)
        report = result.stderr.decode(errors='replace')
        trace = report.partition('Program trace:')[2].partition('Stack trace:')[0]
        if (not result.returncode or label not in trace or 'main' not in trace or
                'scope.cpp:1:' not in trace or 'Parse' in trace or '__ice_ast' not in trace):
            raise SystemExit(f'Missing source context for {label}\n{report}')
