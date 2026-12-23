# How it stays smooth

| Technique | Effect |
|---|---|
| Background **proxies**: large clips (taller than 540 px) are converted to small all-intra MJPEG copies; HEVC decodes on the GPU (D3D11VA) | Every frame of a proxy is a keyframe, so seeking anywhere costs one small decode |
| Proxy queue ordered by the clips nearest the playhead, with a progress bar, per-clip badges and a time-left estimate | The clips you are about to play are ready first, and you always see what is happening |
| **Latest-request-wins** preview thread | Scrubbing never builds a queue of stale frames |
| Preview rendered at the panel's real pixel size, with a Full / Half / Quarter quality switch and a fast-decode mode for clips without a proxy | Less work per frame; smoother playback with many layers |
| Audio clock drives playback | Picture and sound stay in sync; the video drops frames instead of drifting |
| Thumbnails, clip facts and waveforms cached on disk | Re-importing a folder is instant |
| Timeline draws only visible clips; the media bin is a batched list | Thousands of clips cost about the same as twenty |
| The next clip is opened up to a second before its cut | The first picture after a cut takes about 5 ms instead of 19 ms |
| The timeline is drawn once and kept; a moving playhead repaints a narrow strip | About 0.1 ms per step, also with 2000 clips |
| Export draws on several threads, in order, and encodes on the graphics card when it can | 12 s of 1080p with cuts export in about 3.3 s |
| Few decoder threads per render thread; one render thread for long clips with rare keyframes | Up to 60 % less memory, and no picture is decoded three times |

## Measured

On an Intel i5-9500T with UHD 630 graphics, with `perf_test` and short test films in 1080p:

| What | Time |
| --- | --- |
| Draw one frame at the size of the preview | 4 ms |
| Two layers in a crossfade | 8 ms |
| Blur and vignette | 10 ms |
| Jump to any place, preview copy / original | 4 ms / 22 ms |
| Mix 21 ms of sound | 0.2 ms |

A folder of 164 phone videos (89.7 GB, 95 of them in 8K) imports and plays at about 45 preview pictures a second while
the preview copies are made in the background.
