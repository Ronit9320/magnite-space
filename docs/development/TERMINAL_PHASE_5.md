# Phase 5 prerequisites for terminal chat

Track these two outstanding backend contracts from the
[Phase 1 review](https://github.com/Ronit9320/magnite-space/pull/61#issuecomment-8260707345)
in Task 9. Verify both before enabling chat commands.

- [ ] **7. Reject a changed selection before generating tokens.** Add optional
  `expected_selection` to both chat request schemas. Compare `loaded_model`,
  `active_adapter_id` (including explicit null) and location identity when
  available in `_prepare_chat` under the supervisor’s operation reservation.
  Return HTTP 409 with `model_changed`, distinct from busy. Never retry
  against the new selection. Check authenticated OpenAPI support and fail
  safely when the guard is missing. Test model, adapter and location changes
  between status and chat with backend and paired tests. Cover legacy callers
  that omit the guard.
- [ ] **8. Support a per-load context size.** Wire `--context` for `models load`
  and `chat` to optional `context_size` on `POST /inference/load`. Allow 0
  for automatic sizing or 512 through 1,048,576. Apply it within the load
  operation and confirm any required reload. Preserve defaults and existing
  `engine_override` on success, failure and cancellation. Avoid writes to
  `/inference/settings`. Test omission, 0, 4096, both bounds and invalid
  values including 511 with a nondefault override.
