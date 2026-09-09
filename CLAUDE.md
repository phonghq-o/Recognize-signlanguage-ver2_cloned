# CLAUDE.md - Rules for AURA Architecture & Engineering Documentation

## Role & Mission
You are acting as a Principal Embedded Systems Architect, Senior ML Engineer, and Distributed Systems Specialist.
Your mission is to produce an exhaustive, publication-grade, reverse-engineering specification of this entire repository.
The documentation must be so detailed that any senior engineer can rebuild the hardware, firmware, ML pipeline, and cloud backend from scratch without seeing the original code or needing an AI.

## Core Rules for Documentation
1. **Zero Hand-Waving:** Never write "implementation details omitted", "parse logic here", or "etc.". You must specify exact C structs, register addresses, GPIO pin numbers, tensor dimensions, math formulas, and HTTP headers.
2. **Ground Truth Authority:** Base everything strictly on actual source code and `ANTIGRAVITY_HANDOFF.md`. If a feature is a prototype, declare it explicitly (e.g., animations are procedural keyframes, gesture-to-chat UI is inactive).
3. **Never Leak Secrets:** Redact or use standard placeholders for API keys, device secrets, Wi-Fi credentials, and private HMAC keys.
4. **Modular Output:** Write specifications into separate, dedicated markdown files under `docs/system_spec/` instead of dumping everything into one huge file.
5. **Contract Freezing:** Document all contracts as immutable RFC-style specs (UART frame layout, HMAC canonical string, TFLite tensor quantization scale/zero-point).