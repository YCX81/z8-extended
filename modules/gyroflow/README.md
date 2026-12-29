<!-- SPDX-License-Identifier: GPL-3.0-only -->
# Gyroflow data (`modules/gyroflow`)

Records the gyro, accelerometer, rolling shutter and lens data of a movie, and adds them to the movie file after
the recording. Gyroflow then stabilizes the clip without a separate log and without manual synchronization.
N-RAW files are not changed. They get a `.gcsv` file with the same name.

The module is not part of any profile. Build it with `--enable gyroflow`. In the camera it is off until it is
switched on in the settings:

| Setting | Effect |
|---|---|
| Off | Stock behaviour. The sensor has its stock setup, and the module uses no memory and no file |
| On | With in-body stabilization, the movement of the image sensor is subtracted from the gyro data |
| Raw gyro | The gyro data as measured |

## Files on the card

| File | Content |
|---|---|
| `DSC_0001.~GY` | The recorded samples, written during the recording. The module never deletes it |
| `DSC_0001.MOV` / `.MP4` | Gets a second `moov` with one `gpmd` track. The first `moov` does not change |
| `DSC_0001.gcsv` | For N-RAW. With a proxy movie, the proxy also gets the data |
| `DSC_0001.z8a` | Only after a failure: 272 bytes that tell why |
| `FWEXT/GYROJOB.BIN` | The clips that still wait for their data, 128 bytes |

## How it works

- `z8_gyro_stream.c`: capture. The hooks put samples into rings in memory. The background worker writes them to the
  `~GY` file. While the module is on, the ICM-42605 runs at 200 Hz with its FIFO. I save its registers first and write
  them back when the module is switched off.
- `z8_gyro_ols.c`: converts the sample count of the sensor to camera time (integer regression over 12 blocks).
- `z8_gyro_ibis.c`: the sensor position, five samples per frame, as an angular rate. 1 LSB is 1/16 um. With an
  active stabilized lens the subtraction is not used, because the movement of the lens is not known.
- `z8_gyro_embed.c`: the job for one clip. It reads the movie, finds the first frame and the gyro bias in the `~GY`
  file, and writes 512 bytes of `GyroflowProtobuf` per frame.
- `z8_gyro_jobs.c`: the queue. A job does about 15 ms of work in each turn of the worker and closes all
  files after it. It pauses while the camera records.
  After a movie is done the job gives its new size to the camera's file index. Without that, USB
  would send the movie without the new part until the next start.
- `z8_gyro_stream.c` measures the readout time of the sensor from two interrupts of each frame. The end is the
  interrupt of the tone mapper, or that of an image DMA channel in the settings that do not use the tone mapper.
  If there is no measured value, a job uses a table. The table does not know whether oversampling is on.

All code is integer code for EL1. Buffers come from the General pool, about 72 KiB for a job.

## Safety of the movie file

- The new part starts as a `free` box that reaches to the end of the file. The last write changes eight bytes and
  turns it into `mdat`. A movie is therefore valid after a power loss at any moment, and a later job writes over the
  unfinished part.
- Before each write the job checks that the file still has the size it had after the last one. If not, it leaves
  the file alone.
- A removed card, a new recording or a shutdown stops a job. It starts again later. The list on the card keeps up
  to four clips over a restart.
- A movie that the camera did not close properly is not changed.

## Opening the files in Gyroflow

- The numbers of the header fields must be those of `gyroflow.proto` in telemetry-parser. `z8_gyro_tool.py verify-mov`
  checks them. With a wrong one, Gyroflow drops the whole first message and does not know the size of the sensor.
- Gyroflow 1.7.1 does not find the data in a MOV or MP4 by itself. Its Nikon parser takes every file from a Nikon
  camera first, and that parser does not look at this track. Since commit `0c14d5e`, telemetry-parser looks for this
  track first, so newer Gyroflow builds open the movie directly. I tested commit `8236a3b`.
- For 1.7.1, make a `.gcsv` from the `~GY` file on the card with `z8_gyro_tool.py gcsv` and load it as motion data. A
  copy of the movie with the box type `NCTG` renamed to `XCTG` also works, but it loses the Nikon metadata.

## Tools and tests

- `host/z8_gyro_tool.py`: `inspect`, `verify-mov`, `gcsv`, `embed` and `calibrate-ibis` on a computer. `embed` adds the
  data of a `~GY` file to a copy of the movie.
- `tests/test_gyroflow_host.c`: part of `tests/run_host_c_tests.sh`, with ASan/UBSan and TSan.
- `tests/test_gyroflow.py` (in the root folder `tests`): compares the output with the Python implementation.
