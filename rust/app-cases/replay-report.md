# App replay

Build: `'C:\HQuan\102_MyGithub\Q3AFORMAL\rust\app\target\debug\q3aformal-sourcecheck.exe'`

Verdict: PASS

Passed: 18/18

Fallback rate: 5.6% (1/18 cases answered by the original): `elaborate-pdr-pipeline`.

The 18 cases include eight saved product CLI cases (seven native Rust, one C++ fallback) and ten Rust-only `--sat-dimacs` diagnostic cases. The diagnostic cases are not shipped product feature coverage. Every recorded output matches. A separate external-root/filelist golden fixture and direct C++-to-Rust executable comparison also match exactly; that fixture is not part of this 18-case replay.

This replay does not demonstrate full product migration or RTL/SVA proof support. The Rust frontend/source-manager slice still does not generate a formal model or prove properties.
