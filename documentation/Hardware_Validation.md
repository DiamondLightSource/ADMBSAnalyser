# Hardware validation: pixels and final scans

These are commissioning checks, not results from an instrument. Simulator
success does not establish the real server's byte order or the correctness of
the final fixed-like scan reconstruction. Record results for each relevant
LabVIEW and driver release.

## Preparation

- Agree a maintenance window and data-capture method with the instrument
  owner. Use approved detector, beam and acquisition settings; do not alter
  safety interlocks for these tests.
- Record instrument and detector, LabVIEW/server and driver revisions, IOC
  host architecture, ROI, binning, mode, exposure, scan count and image count.
  Save timestamps, message IDs, indices, scan fields, dimensions and lengths.
- Arrange an independently known, non-symmetric image or authorised LabVIEW
  test pattern with values distinguishable under byte swapping. Include
  values greater than 255 and negative values if the test source supports them
  safely. For example, Int32 `0x01020304` is `04 03 02 01` little-endian
  and `01 02 03 04` big-endian. A plausible-looking image is not evidence.
- Capture complete data and live socket traffic and the matching numeric
  NDArrays at addresses 0, 1 and 2, using an approved passive capture or
  instrumented test server. Do not connect a second active client without
  confirming server connection limits; use coordinated sequential runs if
  simultaneous capture is not possible. Sequential runs must use a
  reproducible pattern and cannot by themselves establish frame-by-frame
  equality for changing data.

## Byte-order and orientation check

1. Capture live and acquired frames and their matching IOC arrays. Parse the
   **44-byte big-endian header** separately from each pixel body; check
   dimensions, body lengths, message ID, index and scan association. Data
   bodies are Image1 followed by Image2; live has one body.
2. Decode each body as signed Int32 both little- and big-endian. Compare
   exact pixel values with the independently known source values, not just
   with one another or a display. Include a negative pixel if available.
3. Reverse the order of rows to match the driver's vertical flip, then compare
   all numeric pixels with the corresponding IOC NDArray: acquired Image2 at
   address 0, Image1 at address 2 and live image at address 1. Account for
   the special final-scan handling below.
4. Record the observed wire order and IOC native order. The driver does not
   swap pixel bodies; a mismatch is a data-integrity issue to resolve before
   relying on intensities. Also check plugins and saved output retain the
   expected values and orientation.

## Final fixed-like scan check

Use Fixed mode first. Run a one-scan acquisition and a multi-scan acquisition
(for example, two or three scans) with a reproducible pattern that changes
between scans. Retain the raw Image1 and Image2 for every accepted scan, their
headers, and all address-0 and address-2 callbacks. Include a non-final scan
as a control. Check for skipped indices and correlate callbacks with the
correct messages; repeat an inconclusive run rather than inferring missing
frames.

For a server whose Image2 is an incremental accumulation with a zero initial
baseline, the expected final per-scan image is
`Image2(final) - Image2(previous)`; for one scan use zero as the previous
accumulation. Confirm those server semantics independently, including whether
Image32Main resets between scans. Compare the result and the raw final Image1
with an independent final-scan reference, and compare the published address-2
array exactly after orientation alignment. Perform the reference subtraction
in a wider integer type and flag signed Int32 overflow rather than assuming
wraparound is valid.

The current driver suppresses the initial final Image1 callback and subtracts
its stored address-2 array from the new Image2 before publishing address 2.
It does not explicitly retain the previous accumulated Image2. If the
published result differs from the verified reference, preserve captures and
configuration for investigation; do not treat the workaround as validated.
Repeat for Dither and FixedTrigd only when supported and approved on the
target instrument.
