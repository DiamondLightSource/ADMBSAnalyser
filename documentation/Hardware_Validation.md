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
   address 0, Image1 at address 2 and live image at address 1.
4. Record the observed wire order and IOC native order. The driver does not
   swap pixel bodies; a mismatch is a data-integrity issue to resolve before
   relying on intensities. Also check plugins and saved output retain the
   expected values and orientation.

## Final fixed-like scan check

The driver publishes every scan's Image1 (address 2) and Image2 (address 0)
exactly as received, including the final scan. This relies on two server
properties that should be re-checked for each server release:

- Image2 is the running total including the current scan, so
  Image1(N) = Image2(N) - Image2(N-1).
- The final scan's Image1 is the real final-scan image (an earlier server
  release reset it to zero, which the driver used to work around by
  reconstructing it).

`etc/scripts/real_client.py --final-image-check [numScans] [mode] [frames_ms]`
runs a short Fixed, FixedTrigd or Dither acquisition slowly enough to read
every frame, repeats GET_IMAGE after completion, and reports both properties
together with the pixel byte order (each relation is tested with big- and
little-endian decoding). Expected result: final Image1 not all zero; "accumulated
incl. current" holds; "Image2(N) - Image2(N-1) == final Image1" is true; all of
these with little-endian decoding only. If the final Image1 is zero again, do not
publish it: report the regression to the server owner and reinstate a
reconstruction based on Image2(N) - Image2(N-1), which requires frame N-1 to
have been read.
