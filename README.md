# ECPPS

**Development**: [![Development](https://github.com/ECPPS/ECPPS/actions/workflows/ci_development.yml/badge.svg)](https://github.com/ECPPS/ECPPS/actions/workflows/ci_development.yml)

The implementation of C++ called ECPPS, standard library, compiler, a test suite and examples

Try it live on [Compiler Explorer](https://tymi.godbolt.org/z/daac6x7Y7)

## Quick Start

### 1. Build the Compiler
#### Linux
```bash
git clone https://github.com/ECPPS/ECPPS.git
cd ECPPS
cmake --preset Linux-Clang
cmake --build --preset Linux-Clang-Debug
```
#### Windows
```bash
git clone https://github.com/ECPPS/ECPPS.git
cd ECPPS
cmake --preset Win64-Clang
cmake --build --preset Win64-Clang-RelWithDebInfo
```
### 2. Compile your C++ program
```bash
./out/build/Linux-RelWithDebInfo/compiler/ecpps/Debug/ecpps meow.cpp /out:meow.o
```
### 3. Link your C++ program
> [!WARNING]
> This will be replaced with ecpps-link in the near future

```bash
(whatever linker) meow.o -o meow
```
*(or meow.obj and meow.exe on Windows)*
### 4. Run & enjoy!
```bash
./meow
```

## Support

Currently supporing:
- x86-64 Windows
- x86-64 Linux
Planned:
- ARM64/ARM32/x64-32 Windows
- ARM64/ARM32/x64-32 linux
- AVR8
- RISC-V

## Architecture

This project utilises layered/isolated passes, making it relatively easy for multiple contributors to work together, and for new targets to be added.

The flow is roughly
```mermaid
flowchart TD
     Start(compiler driver) --> collect[Collect Sources]
     collect --> preprocess[Run the preprocessor on each source]
     preprocess --> tokenise[Convert pp-tokens to tokens]
     tokenise --> ast[Consume the tokens and create an AST]
     ast --> IRPass

     subgraph IRPass [IR Generation & Lowering Pass]
         direction LR
         hir[Convert AST to High-level IR] -.->|inline| lir[Lower IR]
     end

     IRPass --> iroptimise[Iterate via optimisation passes]
     iroptimise --> vinst[Convert the ssa IR into virtual instructions]
     iroptimise -->|iterate| iroptimise
     vinst --> encoding[Encode the virtual instructions using the selected encoder]
     encoding --> emitter[Emit bytecode from the encoded nodes]
     emitter --> linker[Link the emitted code by the selected linker]
     linker --> Finish([Program image])
```
