"""Run fatal paths in separate processes, with a timeout for hang regressions."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

compiler, probe = map(lambda value: Path(value).resolve(), sys.argv[1:])


def run(*args):
    result = subprocess.run(args, cwd=work, capture_output=True, timeout=20)
    return result.returncode, result.stderr.decode(errors='replace')


def compile_source(source, *options):
    (work / "sample.cpp").write_text(source)
    return run(compiler, *options, "sample.cpp")


with tempfile.TemporaryDirectory() as folder:
    work = Path(folder)
    for name, stage in [('ast', 'Parsing'), ('ir', 'IR generation'), ('opt', 'Optimisation'),
                        ('codegen', 'Code generation'), ('asm', 'Assembly'), ('link', 'Linking')]:
        code, report = compile_source('int main(){ return 1 + __ice_' + name + '; }')
        assert code and 'deliberate __ice_' + name in report, report
        assert re.search(r'Stage:\s+' + stage, report), report
        assert report.count('Program trace:') == 1 and 'Stack trace:' in report, report
        assert len(re.findall(r'^  #\d+', report.split('Stack trace:')[0], re.M)) <= 3, report

    code, report = compile_source('int main(){return ((1 + __ice_ast));}', '/ice-trace:full')
    assert code and report.index('function  main') < report.index('return statement'), report
    assert report.count('parenthesized expression') >= 2 and 'Current token:' in report, report
    assert '"__ice_ast"' in report and 'sample.cpp:1:' in report, report

    for target in ('ast', 'ir', 'link'):
        code, report = compile_source('int main(){ if (1 + __ice_' + target + ') return 1; return 0; }',
                                      '/ice-trace:full')
        assert code and 'Program trace:' in report, report
        trace = report.split('Program trace:')[1].split('Stack trace:')[0]
        labels = ['function  main', 'if statement', 'condition', 'right operand of  +', 'Current token:']
        positions = [trace.index(label) for label in labels]
        assert positions == sorted(positions) and 'Parse' not in trace and 'AST.cpp' not in trace, trace

    code, report = compile_source('int main(){if(1){if(0) return 1; else return __ice_ast;} return 0;}',
                                  '/ice-trace:full')
    assert code and report.count('if statement') == 2 and 'else branch' in report, report
    code, report = compile_source('int main(){__ice_ir;}', '/ice-trace:off')
    assert code and 'deliberate __ice_ir' in report and 'Program trace:' not in report, report
    code, report = compile_source('int main(){if(false) __ice_link; return 0;}')
    assert code and 'deliberate __ice_link' in report, report
    code, report = compile_source('int main(){int x = __ice_asm; __ice_ir; return x;}')
    assert code and 'deliberate __ice_ir' in report, report
    code, report = compile_source('int main(){int __ice_ir = 1; return __ice_ir;}', '/ice-nodes:off')
    assert not code, report
    code, report = compile_source('int main(){return __ice_ir;}', '/verbose:ast', '/asm', '/out:dump.txt')
    assert not code and 'Internal Compiler Error' not in report, report

    (work / "first.cpp").write_text('int helper(){return __ice_link;}')
    (work / "second.cpp").write_text('int main(){return 0;}')
    code, report = run(compiler, '/ice-trace:full', 'first.cpp', 'second.cpp')
    assert code and 'deliberate __ice_link at first.cpp:' in report and 'function  helper' in report, report
    code, report = compile_source('int main(){return 1 + __ice_ast;}')
    assert code and 'earlier frames omitted' in report and 'right operand of' in report, report

    for switch in ('ice-trace', 'ice-nodes', 'ice-stalls'):
        code, report = compile_source('int main(){return 0;}', '/' + switch + ':bad')
        assert code and 'Internal Compiler Error' not in report, report

    for switch in ('on', 'off'):
        for src in ('int *', 'const', 'int main(){int *', 'int main(){return 0 +'):
            code, report = compile_source(src, '/ice-stalls:' + switch, '/verbose:ast', '/asm', '/out:dump.txt')
            assert 'Internal Compiler Error' not in report, report

    for defines in ('#define A A\n', '#define A B\n#define B A\n'):
        code, report = compile_source(defines + 'int A;', '/verbose:tokens', '/asm', '/out:tokens.txt')
        assert not code, report

    for mode in ('loop', 'recursion', 'crash'):
        code, report = run(probe, mode)
        assert code and 'Internal Compiler Error' in report and 'ICE probe' in report, report
        if mode != 'crash':
            assert 'made no progress' in report, report
    assert run(probe, 'disabled')[0] == 0
