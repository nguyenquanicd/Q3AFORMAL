# App replay

Build: `'C:\HQuan\102_MyGithub\Q3AFORMAL\rust\app\target\debug\q3aformal-sourcecheck.exe'`

Passed: 17/17

Fallback rate: 17.6% (3/17 cases answered by the original)

Product-interface breakdown: 4 of the 7 original CLI cases execute natively (--help, both saved --lex cases, and the supported --parse-project --json fixture); 3 still fall back to C++ (42.9%).

The other 10 cases exercise the Rust-only --sat-dimacs diagnostic harness and do not count as shipped product parity.

Every case matches.
