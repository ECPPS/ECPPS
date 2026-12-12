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
(whatever linker) meow.o -o meow.a
```
(or meow.obj and meow.exe on Windows)
### 4. Link your C++ program
Run & enjoy!

## Support

Currently supporing:
- x86-64 Windows
- x86-64 Linux
Planned:
- ARM64/ARM32/x64-32 Windows
- ARM64/ARM32/x64-32 linux
- AVR8
- RISC-V
