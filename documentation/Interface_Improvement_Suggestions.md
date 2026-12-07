# Interface improvement suggestions

These are proposals, not requirements of the current protocol. Coordinate
changes with the server owner and retain compatibility tests for existing
deployments.

| Proposal | Motivation and implications |
|---|---|
| Push completed frames rather than polling stats then requesting images | Reduces control round trips, but changes flow control, buffering and loss/reconnect semantics on both sides |
| Provide an explicit voltage-reapply action | An unchanged SET may be a no-op; an explicit action would avoid perturbing energy values. The current driver does not send the old perturbation workaround |
| Correct the final fixed-like Image32Main behaviour | Could remove driver reconstruction after validating actual pixel values for single and multiple scans |
| Add a lightweight heartbeat and an explicit ready handshake | Avoid repeated GET-all payloads and the fixed one-second control connection delay; requires a versioned server change |
| Specify byte order, header version, message IDs and stream lifecycle | Avoid guessing compatibility across LabVIEW releases; include test vectors with known pixel values and documented behaviour across START/reconnect |

Driver-side follow-ups and publication blockers are tracked in
[development status](Development_Status.md). `numSteps` is already sent
directly by the current driver; it is not a proposed future SET mapping.
