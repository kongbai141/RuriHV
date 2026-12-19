## Summary

- 

## Verification

- [ ] `patches/*.patch` regenerated and verified with `git apply --check` (if `kernel/` or `uapi/` changed)
- [ ] `python3 modules/pack_modules.py && python3 tools/audit_el2_modules.py` passed
- [ ] `cargo test --manifest-path bridge/Cargo.toml` passed
- [ ] `cd manager && ./gradlew assembleRelease` passed (if `manager/` changed)
