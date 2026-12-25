# Guided recovery

The guided recovery takes you through getting files back, one plain question at a time.

## Opening it

Salvor opens on the guide unless you change that in [Settings](settings.md). To return to it, choose **Help → Recover files step by step**, or click Salvor's logo and name at the top left.

There are five steps: **What happened**, **Drive**, **What to look for**, **Search** and **Your files**. **Next** and **Back** move between them. Once the search starts, the earlier steps can't be changed.

## Step 1: What happened

Choose the closest answer:

- **I deleted files by mistake**: Salvor searches the drive's free space, where deleted files are.
- **I formatted a drive or memory card**: Salvor reads all of it.
- **A drive letter or partition disappeared**: the next step can send you to the tool that finds lost partitions.
- **Windows says “You need to format the disk”**: don't format it. The next step offers Repair if it can fix the partition.
- **The drive is failing**: if it clicks or grinds, turn it off; a data recovery lab has the best chance. The next step offers to copy it to an image file first.
- **Something else, or I'm not sure**: Salvor searches the whole drive for every kind of file it knows.

## Step 2: Drive

Choose the drive the files were on; Salvor only reads it. If no drives are listed, press **Allow Salvor to read drives** (see [Start here](README.md)), or plug the drive in and press **Refresh**. **Recover from a disk image file instead…** opens an image.

Salvor warns you about the drive your computer runs from, BitLocker, and SSDs that erase deleted data themselves (TRIM). If the drive has more than one partition, the guide asks **Which part of the drive?** and suggests one, usually the biggest. **The whole drive** takes longer. After a disappeared partition it doesn't ask: it searches the whole drive.

### When another tool does better

For three answers, the guide then asks **How do you want to get them back?** and marks one way **Recommended**:

- A disappeared partition: **Look for the lost part** opens [Partitions](partitions.md) (TestDisk's Analyse). If it finds the partition, you can copy the files off with their names, without changing the drive.
- “You need to format the disk”: if the partition's boot sector (the record at its start that tells the computer how to open it) is damaged and Repair can fix it, **Repair** with the partition's name opens [Repair](repair.md). Not for an EnCase image (E01), which Salvor only reads: the guide searches it instead.
- A failing drive: **Copy the whole drive first** opens [Create image](create-image.md), which reads the drive one time into an image file on another drive.

**Next** then becomes **Go to Partitions**, **Go to Repair** or **Go to Create image**, and the line beside it says what to press there. The tab opens with the drive chosen and the right control marked. To stay in the guide instead, choose the other answer, **Copy the files out, without their names** (or **Search the drive now**): the guide then searches the drive itself.

## Step 3: What to look for

Tick what you want back: **Photos and pictures**, **Videos**, **Music and recordings**, **Documents**, or **Everything Salvor can find**. Fewer kinds give fewer results to go through; the search takes about as long either way.

## Step 4: Search

**Ready to search** sums up the plan. The search (PhotoRec) recognises files by what is inside them and only makes a list: nothing is copied off the drive until the last step. If Salvor can't keep its list in its usual place (say, it is on the drive being searched), press **Choose a place…** and pick a folder on another drive.

Press **Start the search**. It shows the time left and what it has found. You can keep using your computer, but don't save anything onto that drive. **Stop the search** asks first; the files found so far stay on the list.

## Step 5: Your files

The guide then lists what the search found.

- To choose files, show one kind at a time, type in **Find by name**, or **Sort** by **Name**, **Size** or **Date**. Tick the files you want. **Show it** displays a photo and **Open a copy** opens a file in your usual app, to check it first.
- To rename a file, double-click its name or press F2, then type and press Enter. Files come back with numbers for names, such as `f0123456.jpg`, because the drive's list of names is usually what was lost.
- To save, press the save button (such as **Save 3 files…**) and choose a folder on a different drive. Salvor won't save to the drive you are recovering from. A name that is taken gets a number, such as "Holiday (2).jpg", so nothing is written over. **Save here every time, without asking** skips the question next time. A file the drive couldn't fully read is marked **Saved, with gaps**.

If something is missing, the guide offers wider searches, such as **Search the whole drive**. Save what you want first: a new search replaces the list. **Recover something else** starts again. If you close Salvor, the drive's latest search is still offered on its Deep scan tab.

## Skip the guide

At the top of every step is **Skip the guide, show my drives** (before you answer) or **Skip the guide, show all the tools**. It opens the full window. A chosen drive opens on its Deep scan tab, set up with your choices if the search hasn't started.
