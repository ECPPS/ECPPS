---
title: Release notes
---

# Release notes

Notes for the three most recent nightly releases in this snapshot. [View all releases on GitHub](https://github.com/ECPPS/ECPPS/releases).

## Nightly build · 2026-12-15

[View release and downloads](https://github.com/ECPPS/ECPPS/releases/tag/nightly-20261215-91afb7dbe5a9bedd6bb23346e2f7e189791680a1)

[Compare with nightly-20261214-1c92c9ae671f620ab554e4e32832ac8c1aced80a](https://github.com/ECPPS/ECPPS/compare/1c92c9ae671f620ab554e4e32832ac8c1aced80a...91afb7dbe5a9bedd6bb23346e2f7e189791680a1)

### Other changes

- Inherited member lookup through bases resolution \(\#394\) ([#394](https://github.com/ECPPS/ECPPS/pull/394), [91afb7dbe5a9](https://github.com/ECPPS/ECPPS/commit/91afb7dbe5a9bedd6bb23346e2f7e189791680a1))
- Register class bases\, make the layout base\-aware \& refactor loops into beautiful ranges \(\#393\) ([#393](https://github.com/ECPPS/ECPPS/pull/393), [1523f3b02936](https://github.com/ECPPS/ECPPS/commit/1523f3b029367560843ea42c29d57779f0276e23))
- diagnose narrowing conversions when necessary\, more test \(\#392\) ([#392](https://github.com/ECPPS/ECPPS/pull/392), [e1cba73cfeb6](https://github.com/ECPPS/ECPPS/commit/e1cba73cfeb6e2c3e2b4a5c2f3be18c8c9c0b2ef))
- Support boolean conversions \(\#390\) ([#390](https://github.com/ECPPS/ECPPS/pull/390), [60eabb1e6a47](https://github.com/ECPPS/ECPPS/commit/60eabb1e6a47ccbebc1a3121fd8d0ec88abce834))
- x86\-64 emitting for cmov \(\#389\) ([#389](https://github.com/ECPPS/ECPPS/pull/389), [def9c5cf6362](https://github.com/ECPPS/ECPPS/commit/def9c5cf636238687180de44f707f21e437f8b75))

## Nightly build · 2026-12-14

[View release and downloads](https://github.com/ECPPS/ECPPS/releases/tag/nightly-20261214-1c92c9ae671f620ab554e4e32832ac8c1aced80a)

[Compare with nightly-20261212-f7b2149854d1944a9f6586b3c9c410b4a4d07c25-manual-49021172105-1](https://github.com/ECPPS/ECPPS/compare/f7b2149854d1944a9f6586b3c9c410b4a4d07c25...1c92c9ae671f620ab554e4e32832ac8c1aced80a)

### Other changes

- AST parsing for class base\-clause \(\#386\) ([#386](https://github.com/ECPPS/ECPPS/pull/386), [1c92c9ae671f](https://github.com/ECPPS/ECPPS/commit/1c92c9ae671f620ab554e4e32832ac8c1aced80a))
- \[dcl\.dcl\] static\_assert\-declaration AST parsing \(\#385\) ([#385](https://github.com/ECPPS/ECPPS/pull/385), [b7c41c37e827](https://github.com/ECPPS/ECPPS/commit/b7c41c37e827083c36e882166a825b19348fe1c4))
- Remove Win32\-specific defs from headers\, use using\-declaration \(\#383\) ([#383](https://github.com/ECPPS/ECPPS/pull/383), [44b33131238b](https://github.com/ECPPS/ECPPS/commit/44b33131238b83e9832cf7e8ca79fe706a889c1c))
- \[namespace\.udecl\] using\-declaration \(\#382\) ([#382](https://github.com/ECPPS/ECPPS/pull/382), [5f34b8fb5549](https://github.com/ECPPS/ECPPS/commit/5f34b8fb55496b56b83b0669687c7d665289ebff))
- \<cstdef\> and \<cstdint\> headers initial synopsis \(\#380\) ([#380](https://github.com/ECPPS/ECPPS/pull/380), [fb7c5d90f5c1](https://github.com/ECPPS/ECPPS/commit/fb7c5d90f5c1427a0f3440013a2ca66187ac6568))
- Add platform\-detection macros in the encoder\+ \(\#379\) ([#379](https://github.com/ECPPS/ECPPS/pull/379), [455d69432427](https://github.com/ECPPS/ECPPS/commit/455d69432427907c0905445203567390bf8929bd))
- Add explicit permission\: and rename merge concurrency groups \(\#378\) ([#378](https://github.com/ECPPS/ECPPS/pull/378), [f5d0ec5d2759](https://github.com/ECPPS/ECPPS/commit/f5d0ec5d2759c7169b25436e05b42e05e0d58dad))
- Add const\_cast\, abstract out \*similar\*\, \*reference\-related\* and \*reference\-compatible\* checks \(\#377\) ([#377](https://github.com/ECPPS/ECPPS/pull/377), [2a97143eb522](https://github.com/ECPPS/ECPPS/commit/2a97143eb5225ecbc823158e5302d4cae8f9d3df))
- Add include path to sub diagnostics \(\#374\) ([#374](https://github.com/ECPPS/ECPPS/pull/374), [f7eacebd5085](https://github.com/ECPPS/ECPPS/commit/f7eacebd5085613fd4ef3f04ca364b0eba3ecc71))
- Optimise the clang\-tidy script to use the compilation database \(\#372\) ([#372](https://github.com/ECPPS/ECPPS/pull/372), [aa2465f13860](https://github.com/ECPPS/ECPPS/commit/aa2465f13860b9b2ec05981586f497d98590bec1))
- initial type traits \(\#373\) ([#373](https://github.com/ECPPS/ECPPS/pull/373), [59e79e0d6f2d](https://github.com/ECPPS/ECPPS/commit/59e79e0d6f2dab77c85349eb5d06c46adf619498))

## Nightly build · 2026-12-12

[View release and downloads](https://github.com/ECPPS/ECPPS/releases/tag/nightly-20261212-f7b2149854d1944a9f6586b3c9c410b4a4d07c25-manual-49021172105-1)

[Compare with nightly-20261212-5ddf34c6c0aac8910e9e7d5993a93af1a23d00c9](https://github.com/ECPPS/ECPPS/compare/5ddf34c6c0aac8910e9e7d5993a93af1a23d00c9...f7b2149854d1944a9f6586b3c9c410b4a4d07c25)

### Other changes

- Use an automated script to write the nightly body \(\#370\) ([#370](https://github.com/ECPPS/ECPPS/pull/370), [f7b2149854d1](https://github.com/ECPPS/ECPPS/commit/f7b2149854d1944a9f6586b3c9c410b4a4d07c25))
- Explicit specialisations \(\#369\) ([#369](https://github.com/ECPPS/ECPPS/pull/369), [01e42f57439f](https://github.com/ECPPS/ECPPS/commit/01e42f57439f5afb3e557b35b07d254de557e252))
- use 4 vCPUs for tests \(\#368\) ([#368](https://github.com/ECPPS/ECPPS/pull/368), [ffd53ee64cb9](https://github.com/ECPPS/ECPPS/commit/ffd53ee64cb98825e61b3da56b3ea096f81a5076))
- Tests for stdlib \(\#366\) ([#366](https://github.com/ECPPS/ECPPS/pull/366), [0172a9b48047](https://github.com/ECPPS/ECPPS/commit/0172a9b480470f7afe156cb8979489b1b9bfbac7))
- AST \+ impl for deleting functions \(\#363\) ([#363](https://github.com/ECPPS/ECPPS/pull/363), [3682ec46905f](https://github.com/ECPPS/ECPPS/commit/3682ec46905f01a2a32c708c7da1949ec7bf48cf))
- Value category cast \[static\_cast\] \(\#351\) ([#351](https://github.com/ECPPS/ECPPS/pull/351), [00df7c898720](https://github.com/ECPPS/ECPPS/commit/00df7c898720c217c1f5ce23392d1e71df48a19e))
