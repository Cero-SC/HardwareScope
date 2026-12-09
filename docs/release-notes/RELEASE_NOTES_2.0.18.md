# HardwareScope 2.0.18

- Replaces text-search update manifest parsing with a pinned JSON parser.
- Reads required fields only from the top-level object and validates their types.
- Supports valid escaped JSON strings and ignores unrelated metadata safely.
- Rejects duplicate keys, malformed numbers, invalid UTF-8, trailing junk, and excessive nesting.
- Preserves installer URL restrictions, size limits, and SHA-256 verification.

No additional background polling or runtime DLL is introduced. Existing settings are preserved. This release remains unsigned.
