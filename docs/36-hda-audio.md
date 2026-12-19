# 36 — Native HDA playback

The initial kernel backend supports one synchronous 48 kHz signed 16-bit stereo
PCM buffer, up to 24,000 frames. Run `audiotest` in the kernel shell to play a
quarter second 1 kHz tone. Playback is only initiated by the command or a
kernel caller of `audio_play_pcm`.

The backend discovers PCI class 04/03/00 and accepts a page-aligned 32-bit
memory BAR. It resets the controller, sets up CORB and RIRB DMA rings, and
queries codec function groups and widgets. It selects a stereo DAC directly
connected to an output pin, checks the PCM format, and programs the stream
and pin. More complex mixer routes and codec quirks are not supported yet.

Playback copies caller data into contiguous physical pages and uses a single
output stream descriptor. The caller retains its buffer. The driver owns DMA
pages until playback completes or fails, disables bus mastering before freeing
them, and unmaps the registers on exit. A nonblocking lock prevents concurrent
playback. Register waits have bounded timeouts. The stream completion status
is polled while the calling kernel thread sleeps.

This is a first hardware backend. Userspace audio, mixing, capture, volume
controls, interrupt driven streaming, power management and general codec
routing remain future work. QEMU can expose the controller with
`-device ich9-intel-hda -device hda-output` and an audio backend. Physical
MacBook 7,1 and iMac 11,2 playback requires separate validation. The optional
Linux sound transport remains a prototype.

Run `make audio-test` to boot QEMU with the HDA codec, play the tone twice,
and check the captured WAV for 1 kHz stereo PCM. The second boot checks that
the command fails cleanly without a controller. Set `OVMF_CODE` and
`OVMF_VARS_SRC` to the firmware paths if the MacPorts defaults do not apply.
This test uses QEMU's WAV backend and does not validate physical speakers.
