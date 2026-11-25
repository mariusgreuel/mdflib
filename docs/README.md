# mdflib documentation

Start here when picking up the work.

| Document | Content |
|---|---|
| [mdflib-core-requirements.md](mdflib-core-requirements.md) | Original requirements (source of truth for scope) |
| [decisions.md](decisions.md) | Clarified requirements and design decisions, with rationale |
| [architecture.md](architecture.md) | Layers, repository layout, public API, internal design |
| [roadmap.md](roadmap.md) | Milestones, current status, acceptance criteria per milestone |
| [development.md](development.md) | Building, testing, CI, conventions, dependency policy |
| [MDF-file-format-specification-3.3.1.md](MDF-file-format-specification-3.3.1.md) | MDF 3.3.1 specification |
| [MDF-file-format-specification-4.3.0.md](MDF-file-format-specification-4.3.0.md) | ASAM MDF 4.3.0 specification |

Note: the requirements refer to the specs as `MDF-Specification-3.3.1.md` and
`ASAM_MDF_File-Format-Specification_BS_V4-3-0.md`; the two specification files above
are those documents.

## Current status (short)

See [roadmap.md](roadmap.md) for details.

- Milestone 1 (scaffolding) — done
- Milestone 2 (I/O, byte order, bit extraction, errors, logging) — done
- Milestone 3 (MDF4 parser and metadata API, mdfdump) — done
- Milestone 4 (MDF4 data access and conversions) — done
- Milestone 5 (compressed data, block cache) — done
- Milestone 6 (MDF4 writer) — done
- Milestone 7 (MDF3 read and write) — done
- Milestone 8 (unsorted data) — done
- Milestone 9 (time ranges, performance, docs) — done (Doxygen build not yet verified)
