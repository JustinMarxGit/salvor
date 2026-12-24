# Fix a video file

Fix a video file makes a fixed copy of a video that won't play, doesn't show how long it is, or can't be skipped through. It never changes the video itself.

## When to use it

Use it for an MKV, WebM, MP4 or MOV video that:

- was cut short by a crash, a flat battery or a full card;
- was recorded in a web browser or with OBS, and won't show its length or skip;
- came back from a deep scan and won't play.

The file picker also takes the related M4V, M4A, 3GP, MKA and MK3D files.

It needs no scan and no drive opened in Salvor: it works on any video file you can open.

Open it from **Help → Fix a video file…**. The same button is in [Deep scan](deep-scan.md), under **Files in pieces**, and in [Disk tools](disk-tools.md). You can also search for "fix video" (Ctrl K).

## Fixing a video

1. Under **Video**, press **Choose a video…** and pick the file.
2. Under **Save the copy in**, check the folder. It starts as the video's own folder. Press **Change…** to choose another, or **Use the video's folder** to go back.
3. Press **Fix the video**.

While it works, Salvor shows "Checking the video…" and then "Saving the fixed copy…", with how far it has got. You can close the window: fixing goes on, and Salvor says when it's done. **Stop** keeps no copy and leaves the video as it is.

## Where the copy goes

The copy is named after the video with "(fixed)" added, such as `holiday (fixed).mp4`, in the folder you chose. If that name is taken, it gets a number instead of writing over the other file.

Salvor won't save the copy on the drive you have open in Salvor for recovery, in a folder held in the computer's memory, or in a folder it can't write to. It shows how much room there is, and warns when the copy may not fit: the copy can be as large as the video. If the drive fills up, the copy isn't kept.

If the video is on a memory card or another drive, and no drive is open in Salvor, it reminds you that the copy goes on that drive. If you also want deleted files back from there, save the copy somewhere else.

## A working video

Some damaged videos need another recording to borrow from. Salvor calls it a working video. It's under **A working video to borrow from**: press **Choose a working video…**, or **Remove** to take it away.

### MP4 and MOV (phones and cameras)

Phones and cameras write a list of where each frame is (the index, or `moov`) when recording stops. A recording cut short has none, so it won't play. Salvor can rebuild that list from a working video made by the same phone, camera or app, with the same settings: the same camera (front or back), quality and frame rate. One recorded the same day is the best bet.

When you choose an MP4 or MOV, the working-video section opens for you. If you're not sure you need one, fix the video first: Salvor says "This recording was cut off before it finished" when it does. A video whose index came first in the file, or was written as it recorded, is fixed from its own.

### MKV and WebM (browsers, OBS)

These usually need nothing else. A video recovered in pieces, or damaged at its start, may have lost the part that says what it holds. Salvor then says "The start of this video is missing", and a working video made by the same app or camera, with the same settings, can lend its own.

### When the working video won't do

Salvor tells you why, and you can choose another:

- "The working video doesn't match": it wasn't recorded the same way.
- "The working video can't be used": it is damaged or cut short itself, isn't the same kind of video, or couldn't be opened (its drive may have been unplugged).

Then press **Fix with the working video**.

## What it changes

When it's done, Salvor says what came of it:

- "Fixed copy saved", sometimes with what's missing, such as "with damaged parts left out" or "without its sound";
- "This video is fine as it is": it plays, says how long it is and can be skipped through, so there's nothing to fix. If it still won't play, try another video player.

Under **What Salvor did:**, it lists each change. It may have:

- added or corrected the video's length;
- added an index, so players can skip through it (for MP4 and MOV, rebuilt its list of where each frame is);
- marked where each part of the video ends, which browser recordings leave out;
- borrowed the start, or the description of its tracks, from the working video;
- begun the copy later, where its opening seconds were missing or damaged;
- ended a recording that stops part-way at its last whole frames;
- jumped over damaged parts, giving their times;
- kept a few damaged frames that mostly play, which may show as glitches;
- left out tracks it can't read, and named them.

Salvor reads what most phones and cameras record: H.264 or HEVC video, with AAC or PCM sound. Other tracks, such as a timecode or a phone's extra data, are left out and named. A copy left without its sound or picture says so. Some copies of Salvor can't read AAC sound; the message then says the copy from Salvor's own download page can.

A line in small type gives the details for experts: each track's codec, and the clusters, index points or key frames counted.

Press **Play** to watch the copy, or **Open its folder** to find it. **Fix it again** runs it once more.
