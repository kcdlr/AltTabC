# Third-party notices

## Microsoft PowerToys

This repository includes `third_party/powertoys/AltWindowCycleLogic.h` from Microsoft PowerToys.

- Upstream: https://github.com/microsoft/PowerToys
- Original path: `src/modules/AltWindowCycle/AltWindowCycleLogic.h`
- Commit: `ef22425b767260c18ea1341408878029c0c04346`
- License: MIT; preserved at `third_party/powertoys/LICENSE`

Local status: vendored unchanged. AltTabC calls its pure eligibility, paging, geometry, and modifier helpers from independently designed components; the old PowerToys/`myAltTab` monolithic overlay, DLL ABI, callback bridge, and dedicated overlay-thread plumbing are not included.
