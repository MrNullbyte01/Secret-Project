# Guest executable porting — phase 0

This phase inspects the user's locally supplied Xbox game executable without modifying or executing it.

## 1. PE image inspection

~~~powershell
cargo run --manifest-path engine/nullvi/Cargo.toml -- inspect-pe --game "D:\Games\GTA6\game_scarlett_master.exe" --json > .\game_pe_report.json
~~~

The command reads the file only. It validates DOS/COFF headers, PE32/PE32+ optional headers, the subsystem marker, section RVA/raw layout, and ordinary import descriptors/thunks. Out-of-file section ranges and invalid import RVAs are rejected. A wrapped, signed container or non-standard image may require separate format identification.

## 2. Work selected from the report

- **PE image mapper:** construct a guest virtual image layout from SizeOfImage and section metadata.
- **Relocation applier:** support only relocation types that have been explicitly validated.
- **Import manifest:** define host compatibility mappings for Xbox system DLLs and symbols. Unknown imports must not be reported as successful stubs.
- **Guest memory:** implement image mapping, committed regions, protections and address translation.
- **CPU execution:** choose interpreter/recompiler work only after the target ISA and ABI have been confirmed.

None of those components is claimed as implemented yet. The PE inspector only inventories the input format.

## Safety and compatibility boundary

The inspector does not write to or execute the game image, bypass DRM/signature checks, or decrypt protected content. Future loader work should focus on documented PE structures and legitimate host API compatibility.

**Success criterion:** produce a valid JSON report for the user's build and confirm its architecture, subsystem, sections and imports. This does not mean GTA VI launches or runs.
