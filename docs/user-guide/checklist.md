# User guide checklist

Every control in the CutPro window, taken from the QML source of the app. An entry is ticked when it has its own documentation entry with screenshots taken in the running app.

How to read it: **Kind** says what type of control it is, **Source** is the file and line that creates it. One line can stand for a repeated control, for example the mute button that every track has.

## Summary

| # | Section | Controls | Done |
| :-- | :-- | --: | :-: |
| 1 | Timeline toolbar | 38 | x |
| 2 | Timeline tabs, track headers, lanes, clips and markers | 52 | x |
| 3 | Top bar and menus | 58 |   |
| 4 | Preview, Source monitor and camera view | 52 |   |
| 5 | Left rail and Media library | 68 |   |
| 6 | Audio browser | 22 |   |
| 7 | Text browser | 19 |   |
| 8 | Stock browser | 6 |   |
| 9 | Images studio | 77 |   |
| 10 | Stickers and Effects browsers | 26 |   |
| 11 | Captions | 92 |   |
| 12 | Templates | 24 |   |
| 13 | Inspector: no selection, Basic and Speed | 50 |   |
| 14 | Inspector: Animation | 38 |   |
| 15 | Inspector: Color | 74 |   |
| 16 | Inspector: FX | 117 |   |
| 17 | Inspector: Mask | 33 |   |
| 18 | Inspector: Audio | 42 |   |
| 19 | Inspector: Text | 67 |   |
| 20 | Inspector: Transition | 29 |   |
| 21 | Keyframe curve editor | 18 |   |
| 22 | Video scopes | 2 |   |
| 23 | Audio mixer | 36 |   |
| 24 | Export | 68 |   |
| 25 | Convert, Upscale and timeline exchange | 58 |   |
| 26 | Other dialogs | 80 |   |
| 27 | Keyboard shortcuts | 72 |   |
| | **Total** | **1318** | |

## 1. Timeline toolbar

### Toolbar

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 1.1 | Select & Move Tool | Tool button | `TimelinePanel.qml:622` |
| x | 1.2 | Ripple Trim Tool | Tool button | `TimelinePanel.qml:622` |
| x | 1.3 | Rolling Edit Tool | Tool button | `TimelinePanel.qml:622` |
| x | 1.4 | Slip Source Window Tool | Tool button | `TimelinePanel.qml:622` |
| x | 1.5 | Slide Clip Tool | Tool button | `TimelinePanel.qml:622` |
| x | 1.6 | Split at Playhead | Icon button | `TimelinePanel.qml:635` |
| x | 1.7 | Delete Selected | Icon button | `TimelinePanel.qml:643` |
| x | 1.8 | Duplicate Clip | Icon button | `TimelinePanel.qml:653` |
| x | 1.9 | Add Marker at Playhead | Icon button | `TimelinePanel.qml:665` |
| x | 1.10 | Camera View | Icon button | `TimelinePanel.qml:673` |
| x | 1.11 | Insert 3s Freeze Frame at Playhead | Icon button | `TimelinePanel.qml:683` |
| x | 1.12 | Group Selected Clips / Ungroup Clips | Icon button | `TimelinePanel.qml:692` |
| x | 1.13 | Nest Selected Clips into Compound Sequence | Icon button | `TimelinePanel.qml:710` |
| x | 1.14 | Insert Adjustment Layer above V1 | Icon button | `TimelinePanel.qml:719` |
| x | 1.15 | Cancel Video Stabilization / Stabilize Selected Video Clip | Icon button | `TimelinePanel.qml:727` |
| x | 1.16 | Stop Scene Cut Scan / Auto Detect & Split Scene Cuts | Icon button | `TimelinePanel.qml:742` |
| x | 1.17 | Toggle Keyframe Cubic Bezier Curve Editor | Icon button | `TimelinePanel.qml:757` |
| x | 1.18 | More | Button | `TimelinePanel.qml:766` |
| x | 1.19 | Linked A/V Selection (Hold Alt while trimming for J/L-cut split edits) | Icon button | `TimelinePanel.qml:785` |
| x | 1.20 | Timeline Snapping | Icon button | `TimelinePanel.qml:797` |
| x | 1.21 | Zoom Out Timeline | Icon button | `TimelinePanel.qml:811` |
| x | 1.22 | Zoom slider | Slider | `TimelinePanel.qml:819` |
| x | 1.23 | Zoom In Timeline | Icon button | `TimelinePanel.qml:856` |
| x | 1.24 | Fit Timeline to Window | Icon button | `TimelinePanel.qml:864` |

### "More" menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 1.25 | Freeze Frame (3s) | Menu item | `TimelinePanel.qml:141` |
| x | 1.26 | Unreverse Clip / Reverse Clip | Menu item | `TimelinePanel.qml:146` |
| x | 1.27 | Add Cross Dissolve | Menu item | `TimelinePanel.qml:151` |
| x | 1.28 | Group Selected Clips | Menu item | `TimelinePanel.qml:160` |
| x | 1.29 | Ungroup Clips | Menu item | `TimelinePanel.qml:166` |
| x | 1.30 | Nest into Sequence | Menu item | `TimelinePanel.qml:172` |
| x | 1.31 | Insert Adjustment Layer | Menu item | `TimelinePanel.qml:178` |
| x | 1.32 | Multi-Camera Clip... | Menu item | `TimelinePanel.qml:183` |
| x | 1.33 | Stop Video Stabilization / Stabilize Selected Clip | Menu item | `TimelinePanel.qml:190` |
| x | 1.34 | Stop Scene Cut Scan / Auto Detect & Split Scenes | Menu item | `TimelinePanel.qml:198` |
| x | 1.35 | Stop Rendering / Render Slow Parts | Menu item | `TimelinePanel.qml:209` |
| x | 1.36 | Render Selected Clips | Menu item | `TimelinePanel.qml:218` |
| x | 1.37 | Delete All Renders | Menu item | `TimelinePanel.qml:224` |
| x | 1.38 | Ripple Delete | Menu item | `TimelinePanel.qml:232` |

## 2. Timeline tabs, track headers, lanes, clips and markers

### Sequence tabs

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.1 | Sequence tab (click to open, double-click to rename) | Click or drag area | `TimelinePanel.qml:366` |
| x | 2.2 | Rename field | Text field | `TimelinePanel.qml:406` |
| x | 2.3 | Close Sequence Tab | Icon button | `TimelinePanel.qml:436` |
| x | 2.4 | Create New Empty Sequence | Icon button | `TimelinePanel.qml:449` |
| x | 2.5 | Open Sequence... | Drop-down | `TimelinePanel.qml:457` |
| x | 2.6 | Previous Frame (Left Arrow) | Icon button | `TimelinePanel.qml:491` |
| x | 2.7 | Pause (Space) / Play (Space) | Icon button | `TimelinePanel.qml:499` |
| x | 2.8 | Next Frame (Right Arrow) | Icon button | `TimelinePanel.qml:508` |
| x | 2.9 | Unmute Audio / Mute Audio | Icon button | `TimelinePanel.qml:516` |
| x | 2.10 | Dock Preview | Button | `TimelinePanel.qml:527` |
| x | 2.11 | Stop Rendering | Icon button | `TimelinePanel.qml:569` |
| x | 2.12 | Delete Active Sequence (blocked if nested elsewhere) | Icon button | `TimelinePanel.qml:588` |

### Track headers

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.13 | Scroll tracks over the headers | Mouse wheel | `TimelinePanel.qml:937` |
| x | 2.14 | Track target | Icon button | `TimelinePanel.qml:1014` |
| x | 2.15 | Mute / Hide Track | Icon button | `TimelinePanel.qml:1034` |
| x | 2.16 | Solo (S) | Click or drag area | `TimelinePanel.qml:1065` |
| x | 2.17 | Lock Track | Icon button | `TimelinePanel.qml:1075` |
| x | 2.18 | Sync-Lock Track (propagates ripple shifts) | Icon button | `TimelinePanel.qml:1086` |
| x | 2.19 | Magnetic Track (closes gaps automatically) | Icon button | `TimelinePanel.qml:1097` |

### Ruler, lanes, clips and playhead

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.20 | Horizontal scrolling with the wheel | Mouse wheel | `TimelinePanel.qml:1257` |
| x | 2.21 | Vertical scrolling with the wheel | Mouse wheel | `TimelinePanel.qml:1264` |
| x | 2.22 | Time ruler | Click or drag area | `TimelinePanel.qml:1370` |
| x | 2.23 | Empty place on a track | Click or drag area | `TimelinePanel.qml:1456` |
| x | 2.24 | Empty template slot (drop media here) | Drop area | `TimelinePanel.qml:1555` |
| x | 2.25 | Keyframe on a clip | Click or drag area | `TimelinePanel.qml:1781` |
| x | 2.26 | Clip (select, move, open menu) | Click or drag area | `TimelinePanel.qml:1795` |
| x | 2.27 | Left edge of a clip | Click or drag area | `TimelinePanel.qml:1935` |
| x | 2.28 | Right edge of a clip | Click or drag area | `TimelinePanel.qml:1990` |
| x | 2.29 | Transition | Click or drag area | `TimelinePanel.qml:2072` |
| x | 2.30 | Cover sign | Click or drag area | `TimelinePanel.qml:2244` |
| x | 2.31 | Playhead | Click or drag area | `TimelinePanel.qml:2300` |

### Clip right-click menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.32 | Split at Playhead | Menu item | `TimelinePanel.qml:244` |
| x | 2.33 | Duplicate | Menu item | `TimelinePanel.qml:249` |
| x | 2.34 | Copy | Menu item | `TimelinePanel.qml:255` |
| x | 2.35 | Copy Attributes | Menu item | `TimelinePanel.qml:261` |
| x | 2.36 | Paste Attributes... | Menu item | `TimelinePanel.qml:267` |
| x | 2.37 | Replace Clip... | Menu item | `TimelinePanel.qml:273` |
| x | 2.38 | Delete | Menu item | `TimelinePanel.qml:279` |
| x | 2.39 | Ripple Delete | Menu item | `TimelinePanel.qml:284` |
| x | 2.40 | Detach Audio | Menu item | `TimelinePanel.qml:292` |
| x | 2.41 | Merge Audio Clips | Menu item | `TimelinePanel.qml:297` |
| x | 2.42 | Stabilize Video Clip | Menu item | `TimelinePanel.qml:305` |
| x | 2.43 | Detect & Split Scene Cuts | Menu item | `TimelinePanel.qml:310` |
| x | 2.44 | Multi-Camera Clip... | Menu item | `TimelinePanel.qml:315` |
| x | 2.45 | Nest into Sequence | Menu item | `TimelinePanel.qml:320` |

### Markers and marker editor

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.46 | Marker flag (click, drag, double-click) | Click or drag area | `TimelineMarkers.qml:75` |
| x | 2.47 | Marker editor | Popup | `TimelineMarkers.qml:127` |
| x | 2.48 | Marker name | Text field | `TimelineMarkers.qml:164` |
| x | 2.49 | Note | Text box | `TimelineMarkers.qml:174` |
| x | 2.50 | Marker colors | Click or drag area | `TimelineMarkers.qml:206` |
| x | 2.51 | Delete marker | Icon button | `TimelineMarkers.qml:217` |

### Timeline height

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
| x | 2.52 | Timeline height handle (drag; double-click to reset) | Click or drag area | `Main.qml:615` |

## 3. Top bar and menus

### Top bar

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.1 | File | Menu button | `TopBar.qml:407` |
|   | 3.2 | Edit | Menu button | `TopBar.qml:416` |
|   | 3.3 | Sequence | Menu button | `TopBar.qml:425` |
|   | 3.4 | Help | Menu button | `TopBar.qml:434` |
|   | 3.5 | Undo | Icon button | `TopBar.qml:451` |
|   | 3.6 | Redo | Icon button | `TopBar.qml:462` |
|   | 3.7 | Canvas button (for example "16:9 · 1080p") | Button | `TopBar.qml:518` |
|   | 3.8 | Proxy playback | Icon button | `TopBar.qml:535` |
|   | 3.9 | Toggle Video Scopes — Waveform, Parade, Vectorscope, Histogram | Icon button | `TopBar.qml:549` |
|   | 3.10 | Toggle Audio Mixer & DSP Rack | Icon button | `TopBar.qml:558` |
|   | 3.11 | Queue button | Button | `TopBar.qml:567` |
|   | 3.12 | Export | Button | `TopBar.qml:579` |

### File menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.13 | New Project | Menu item | `TopBar.qml:102` |
|   | 3.14 | Open Project... | Menu item | `TopBar.qml:106` |
|   | 3.15 | Save Project | Menu item | `TopBar.qml:111` |
|   | 3.16 | Save Project As... | Menu item | `TopBar.qml:122` |
|   | 3.17 | Collect Project in One Folder... | Menu item | `TopBar.qml:127` |
|   | 3.18 | Find Missing Files... | Menu item | `TopBar.qml:131` |
|   | 3.19 | Save as Template (.cptpl)... | Menu item | `TopBar.qml:138` |
|   | 3.20 | Import Timeline... | Menu item | `TopBar.qml:142` |
|   | 3.21 | Export Timeline... | Menu item | `TopBar.qml:146` |
|   | 3.22 | Export Video / Audio... | Menu item | `TopBar.qml:153` |
|   | 3.23 | Export Queue ( / Export Queue... | Menu item | `TopBar.qml:158` |
|   | 3.24 | Convert or Compress Files... | Menu item | `TopBar.qml:164` |
|   | 3.25 | Upscale Video... | Menu item | `TopBar.qml:168` |

### Edit menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.26 | Undo | Menu item | `TopBar.qml:178` |
|   | 3.27 | Redo | Menu item | `TopBar.qml:184` |
|   | 3.28 | Copy Clip | Menu item | `TopBar.qml:193` |
|   | 3.29 | Paste at Playhead | Menu item | `TopBar.qml:199` |
|   | 3.30 | Duplicate Clip | Menu item | `TopBar.qml:205` |
|   | 3.31 | Copy Attributes | Menu item | `TopBar.qml:214` |
|   | 3.32 | Paste Attributes... | Menu item | `TopBar.qml:220` |
|   | 3.33 | Replace Clip... | Menu item | `TopBar.qml:226` |
|   | 3.34 | Split at Playhead | Menu item | `TopBar.qml:235` |
|   | 3.35 | Delete | Menu item | `TopBar.qml:240` |
|   | 3.36 | Ripple Delete | Menu item | `TopBar.qml:247` |
|   | 3.37 | Memory and Caches... | Menu item | `TopBar.qml:256` |
|   | 3.38 | Keyboard Shortcuts... | Menu item | `TopBar.qml:260` |

### Sequence menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.39 | Canvas & Aspect Ratio... | Menu item | `TopBar.qml:299` |
|   | 3.40 | New Empty Sequence | Menu item | `TopBar.qml:303` |
|   | 3.41 | Insert Adjustment Layer | Menu item | `TopBar.qml:310` |
|   | 3.42 | Nest Selected Clips | Menu item | `TopBar.qml:315` |
|   | 3.43 | Set Cover at Playhead | Menu item | `TopBar.qml:321` |
|   | 3.44 | Add Marker | Menu item | `TopBar.qml:328` |
|   | 3.45 | Next Marker | Menu item | `TopBar.qml:333` |
|   | 3.46 | Previous Marker | Menu item | `TopBar.qml:339` |
|   | 3.47 | Delete All Markers | Menu item | `TopBar.qml:345` |
|   | 3.48 | Multi-Camera Clip... | Menu item | `TopBar.qml:353` |
|   | 3.49 | Close Camera View / Camera View | Menu item | `TopBar.qml:357` |

### Help menu

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.50 | Keyboard Shortcuts... | Menu item | `TopBar.qml:282` |
|   | 3.51 | About & Open Source Licenses... | Menu item | `TopBar.qml:289` |

### Recovery and export queue banners

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 3.52 | Recover | Button | `Main.qml:375` |
|   | 3.53 | Discard | Button | `Main.qml:383` |
|   | 3.54 | Continue | Button | `Main.qml:428` |
|   | 3.55 | Retry Interrupted | Button | `Main.qml:438` |
|   | 3.56 | Open Queue | Button | `Main.qml:448` |
|   | 3.57 | Clear | Button | `Main.qml:456` |
|   | 3.58 | Dismiss | Button | `Main.qml:464` |

## 4. Preview, Source monitor and camera view

### Transport bar

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.1 | Jump to Start (Home) | Icon button | `ViewportPanel.qml:1596` |
|   | 4.2 | Previous Frame (Left Arrow) | Icon button | `ViewportPanel.qml:1604` |
|   | 4.3 | Play / Pause | Click or drag area | `ViewportPanel.qml:1629` |
|   | 4.4 | Next Frame (Right Arrow) | Icon button | `ViewportPanel.qml:1643` |
|   | 4.5 | Jump to End (End) | Icon button | `ViewportPanel.qml:1651` |
|   | 4.6 | Preview quality | Drop-down | `ViewportPanel.qml:1666` |
|   | 4.7 | Toggle Custom Motion Path Overlay | Icon button | `ViewportPanel.qml:1684` |
|   | 4.8 | Set Video Cover Frame at Playhead | Icon button | `ViewportPanel.qml:1701` |
|   | 4.9 | Monitor Volume & Mute | Icon button | `ViewportPanel.qml:1713` |
|   | 4.10 | Toggle Blurred Canvas Backdrop | Icon button | `ViewportPanel.qml:1728` |
|   | 4.11 | Canvas & Sequence Settings ( | Icon button | `ViewportPanel.qml:1743` |
|   | 4.12 | Exit Full Screen (F11 / Esc) / Full Screen (F11) | Icon button | `ViewportPanel.qml:1752` |
|   | 4.13 | Dock Preview Back (Alt+P) / Pop Out Preview Window (Alt+P) | Icon button | `ViewportPanel.qml:1763` |

### Monitor volume popup

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.14 | Monitor volume | Popup | `ViewportPanel.qml:36` |
|   | 4.15 | Mute | Icon button | `ViewportPanel.qml:78` |
|   | 4.16 | Monitor volume | Slider | `ViewportPanel.qml:88` |

### On-picture tools

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.17 | Cancel Eyedropper (Esc) | Icon button | `ViewportPanel.qml:244` |
|   | 4.18 | Done | Button | `ViewportPanel.qml:296` |
|   | 4.19 | Pick Source or Timeline side | Click or drag area | `ViewportPanel.qml:457` |
|   | 4.20 | Picture handles: move, scale, rotate, crop, masks | Click or drag area | `ViewportPanel.qml:925` |
|   | 4.21 | Object brush | Click or drag area | `ViewportPanel.qml:1329` |
|   | 4.22 | Box | Button | `ViewportPanel.qml:1394` |
|   | 4.23 | Follow | Button | `ViewportPanel.qml:1403` |
|   | 4.24 | Preview | Button | `ViewportPanel.qml:1412` |
|   | 4.25 | Remove | Button | `ViewportPanel.qml:1421` |
|   | 4.26 | Done | Icon button | `ViewportPanel.qml:1429` |
|   | 4.27 | Scrub bar (pop-out window) | Click or drag area | `ViewportPanel.qml:1523` |

### Object marking overlay

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.28 | Draw a box | Click or drag area | `MarkObjectOverlay.qml:29` |
|   | 4.29 | Move the box | Click or drag area | `MarkObjectOverlay.qml:61` |
|   | 4.30 | Resize the box by a corner | Click or drag area | `MarkObjectOverlay.qml:96` |
|   | 4.31 | Find Face | Button | `MarkObjectOverlay.qml:144` |
|   | 4.32 | Brush | Button | `MarkObjectOverlay.qml:154` |
|   | 4.33 | Follow | Button | `MarkObjectOverlay.qml:164` |
|   | 4.34 | Preview | Button | `MarkObjectOverlay.qml:174` |
|   | 4.35 | Remove / Start | Button | `MarkObjectOverlay.qml:184` |
|   | 4.36 | Done / Cancel | Icon button | `MarkObjectOverlay.qml:192` |

### Source monitor header

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.37 | Source / Timeline | Choice bar | `SourceMonitorHeader.qml:27` |
|   | 4.38 | Show the source and the timeline side by side | Icon button | `SourceMonitorHeader.qml:47` |
|   | 4.39 | Close the source | Icon button | `SourceMonitorHeader.qml:56` |

### Source monitor bar

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.40 | Source position bar | Click or drag area | `SourceMonitorBar.qml:103` |
|   | 4.41 | Start the part here | Icon button | `SourceMonitorBar.qml:120` |
|   | 4.42 | End the part here | Icon button | `SourceMonitorBar.qml:129` |
|   | 4.43 | Go to the start of the part | Icon button | `SourceMonitorBar.qml:138` |
|   | 4.44 | Go to the end of the part | Icon button | `SourceMonitorBar.qml:145` |
|   | 4.45 | Use the whole file | Icon button | `SourceMonitorBar.qml:152` |
|   | 4.46 | Insert | Button | `SourceMonitorBar.qml:169` |
|   | 4.47 | Overwrite | Button | `SourceMonitorBar.qml:178` |

### Camera view

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 4.48 | Camera pictures: click to cut, Ctrl+click to change | Click or drag area | `MulticamView.qml:77` |
|   | 4.49 | Show this camera one frame earlier | Icon button | `MulticamView.qml:100` |
|   | 4.50 | Show this camera one frame later | Icon button | `MulticamView.qml:108` |
|   | 4.51 | Sound follows | Switch | `MulticamView.qml:149` |
|   | 4.52 | Close the camera view | Icon button | `MulticamView.qml:154` |

## 5. Left rail and Media library

### File windows of the left panel

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 5.1 | Import Media Files | File window | `MediaBinPanel.qml:46` |
|   | 5.2 | Import Custom Sticker / Graphic | File window | `MediaBinPanel.qml:57` |
|   | 5.3 | Import Transition Preset (.cptran) | File window | `MediaBinPanel.qml:68` |
|   | 5.4 | Export Transition Preset (.cptran) | File window | `MediaBinPanel.qml:76` |

### Left rail

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 5.5 | Drop files to import | Drop area | `MediaBinPanel.qml:149` |
|   | 5.6 | Media | Panel tab | `MediaBinPanel.qml:275` |
|   | 5.7 | Audio | Panel tab | `MediaBinPanel.qml:281` |
|   | 5.8 | Text | Panel tab | `MediaBinPanel.qml:286` |
|   | 5.9 | Stock | Panel tab | `MediaBinPanel.qml:291` |
|   | 5.10 | Images | Panel tab | `MediaBinPanel.qml:296` |
|   | 5.11 | Stickers | Panel tab | `MediaBinPanel.qml:301` |
|   | 5.12 | Effects | Panel tab | `MediaBinPanel.qml:306` |
|   | 5.13 | Captions | Panel tab | `MediaBinPanel.qml:311` |
|   | 5.14 | Templates | Panel tab | `MediaBinPanel.qml:317` |

### Media panel

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 5.15 | Make proxies for | Drop-down | `MediaLibraryView.qml:458` |
|   | 5.16 | Importing... / Import | Button | `MediaLibraryView.qml:472` |
|   | 5.17 | Search all media | Text field | `MediaLibraryView.qml:507` |
|   | 5.18 | Clear search | Icon button | `MediaLibraryView.qml:527` |
|   | 5.19 | New folder | Icon button | `MediaLibraryView.qml:537` |
|   | 5.20 | Sort by | Icon button | `MediaLibraryView.qml:542` |
|   | 5.21 | Sort order items | Menu item | `MediaLibraryView.qml:553` |
|   | 5.22 | More | Icon button | `MediaLibraryView.qml:564` |
|   | 5.23 | Find | Button | `MediaLibraryView.qml:594` |
|   | 5.24 | Folder path (breadcrumbs) | Click or drag area | `MediaLibraryView.qml:638` |
|   | 5.25 | Drop media on a path folder | Drop area | `MediaLibraryView.qml:646` |
|   | 5.26 | Media and folder cards (click, double-click, drag, right-click) | Click or drag area | `MediaLibraryView.qml:811` |
|   | 5.27 | Drop media on a folder card | Drop area | `MediaLibraryView.qml:858` |
|   | 5.28 | Folder options | Icon button | `MediaLibraryView.qml:888` |
|   | 5.29 | Open in the source monitor, to choose the part you need | Icon button | `MediaLibraryView.qml:1022` |
|   | 5.30 | More options | Icon button | `MediaLibraryView.qml:1033` |
|   | 5.31 | Add to timeline (+) | Click or drag area | `MediaLibraryView.qml:1059` |
|   | 5.32 | Input color of the selection | Drop-down | `MediaLibraryView.qml:1090` |
|   | 5.33 | Move | Button | `MediaLibraryView.qml:1133` |
|   | 5.34 | Remove | Button | `MediaLibraryView.qml:1134` |

### Media menus

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 5.35 | Open | Menu item | `MediaLibraryView.qml:335` |
|   | 5.36 | Rename... | Menu item | `MediaLibraryView.qml:336` |
|   | 5.37 | Move to Folder... | Menu item | `MediaLibraryView.qml:337` |
|   | 5.38 | Remove Folder, Keep Files | Menu item | `MediaLibraryView.qml:339` |
|   | 5.39 | Select All | Menu item | `MediaLibraryView.qml:344` |
|   | 5.40 | Remove Unused Files... | Menu item | `MediaLibraryView.qml:345` |
|   | 5.41 | Find Missing Files... | Menu item | `MediaLibraryView.qml:354` |
|   | 5.42 | Collect Project in One Folder... | Menu item | `MediaLibraryView.qml:355` |
|   | 5.43 | Add to Timeline | Menu item | `MediaLibraryView.qml:365` |
|   | 5.44 | Open in Source Monitor | Menu item | `MediaLibraryView.qml:373` |
|   | 5.45 | Insert at Playhead | Menu item | `MediaLibraryView.qml:378` |
|   | 5.46 | Replace Selected Clip | Menu item | `MediaLibraryView.qml:383` |
|   | 5.47 | Insert & Detect Scene Cuts | Menu item | `MediaLibraryView.qml:389` |
|   | 5.48 | Stop Proxy Generation / Generate 540p Proxy | Menu item | `MediaLibraryView.qml:400` |
|   | 5.49 | Input Color... | Menu item | `MediaLibraryView.qml:414` |
|   | 5.50 | Move to Folder... | Menu item | `MediaLibraryView.qml:425` |
|   | 5.51 | Find Missing File... | Menu item | `MediaLibraryView.qml:426` |
|   | 5.52 | Remove Selected from Project / Remove from Project | Menu item | `MediaLibraryView.qml:432` |

### Media dialogs

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 5.53 | New folder / Rename folder | Dialog | `MediaLibraryView.qml:64` |
|   | 5.54 | Folder name | Text field | `MediaLibraryView.qml:79` |
|   | 5.55 | Cancel | Button | `MediaLibraryView.qml:90` |
|   | 5.56 | Rename / Create | Button | `MediaLibraryView.qml:91` |
|   | 5.57 | Move to folder | Dialog | `MediaLibraryView.qml:100` |
|   | 5.58 | Folder list | Click or drag area | `MediaLibraryView.qml:135` |
|   | 5.59 | New folder | Button | `MediaLibraryView.qml:147` |
|   | 5.60 | Remove files from the project | Dialog | `MediaLibraryView.qml:157` |
|   | 5.61 | Cancel | Button | `MediaLibraryView.qml:188` |
|   | 5.62 | Remove | Button | `MediaLibraryView.qml:189` |
|   | 5.63 | Remove unused files | Dialog | `MediaLibraryView.qml:201` |
|   | 5.64 | Cancel / Close | Button | `MediaLibraryView.qml:238` |
|   | 5.65 | Remove | Button | `MediaLibraryView.qml:239` |
|   | 5.66 | Input Color | Dialog | `MediaLibraryView.qml:251` |
|   | 5.67 | Input color profiles | Click or drag area | `MediaLibraryView.qml:305` |
|   | 5.68 | Close | Button | `MediaLibraryView.qml:325` |

## 6. Audio browser

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 6.1 | Import Your Own Music or Sounds | File window | `AudioBrowser.qml:33` |
|   | 6.2 | Extract Audio from a Video | File window | `AudioBrowser.qml:41` |
|   | 6.3 | Stop / Listen | Icon button | `AudioBrowser.qml:87` |
|   | 6.4 | Favorite (heart) | Icon button | `AudioBrowser.qml:121` |
|   | 6.5 | Use as background music for the whole video | Icon button | `AudioBrowser.qml:129` |
|   | 6.6 | Add at the playhead | Icon button | `AudioBrowser.qml:138` |
|   | 6.7 | Import | Button | `AudioBrowser.qml:161` |
|   | 6.8 | Music / Effects / Project / Record | Choice bar | `AudioBrowser.qml:172` |
|   | 6.9 | Cancel / Dismiss | Icon button | `AudioBrowser.qml:198` |
|   | 6.10 | Search music... / Search sound effects... | Text field | `AudioBrowser.qml:214` |
|   | 6.11 | Mood or category chips | Click or drag area | `AudioBrowser.qml:249` |
|   | 6.12 | Built-in sound row | List row | `AudioBrowser.qml:279` |
|   | 6.13 | Lower background music under speech | Switch | `AudioBrowser.qml:294` |
|   | 6.14 | From video | Button | `AudioBrowser.qml:318` |
|   | 6.15 | Copy credits | Button | `AudioBrowser.qml:327` |
|   | 6.16 | Project sound row | List row | `AudioBrowser.qml:361` |
|   | 6.17 | License or credit, e.g. artist and source | Text field | `AudioBrowser.qml:370` |
|   | 6.18 | Microphone | Drop-down | `AudioBrowser.qml:398` |
|   | 6.19 | Look for microphones again | Icon button | `AudioBrowser.qml:405` |
|   | 6.20 | Play the timeline while recording | Switch | `AudioBrowser.qml:413` |
|   | 6.21 | Opening microphone... / Stop and add / Saving... / Record voiceover | Button | `AudioBrowser.qml:462` |
|   | 6.22 | Throw this take away | Icon button | `AudioBrowser.qml:475` |

## 7. Text browser

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 7.1 | Import Text Preset (.cptext) | File window | `TextPresetBrowser.qml:22` |
|   | 7.2 | Export Text Preset (.cptext) | File window | `TextPresetBrowser.qml:30` |
|   | 7.3 | Delete text preset | Popup | `TextPresetBrowser.qml:85` |
|   | 7.4 | Cancel | Button | `TextPresetBrowser.qml:96` |
|   | 7.5 | Delete | Button | `TextPresetBrowser.qml:100` |
|   | 7.6 | Save text preset | Popup | `TextPresetBrowser.qml:111` |
|   | 7.7 | Preset name | Text field | `TextPresetBrowser.qml:124` |
|   | 7.8 | Cancel | Button | `TextPresetBrowser.qml:135` |
|   | 7.9 | Save | Button | `TextPresetBrowser.qml:139` |
|   | 7.10 | Add Text | Button | `TextPresetBrowser.qml:162` |
|   | 7.11 | Search text presets... | Text field | `TextPresetBrowser.qml:172` |
|   | 7.12 | Text preset categories | Click or drag area | `TextPresetBrowser.qml:208` |
|   | 7.13 | Dismiss | Icon button | `TextPresetBrowser.qml:235` |
|   | 7.14 | Save selected | Button | `TextPresetBrowser.qml:243` |
|   | 7.15 | Import | Button | `TextPresetBrowser.qml:250` |
|   | 7.16 | Text preset cards | Click or drag area | `TextPresetBrowser.qml:305` |
|   | 7.17 | Apply this look to the selected text | Icon button | `TextPresetBrowser.qml:346` |
|   | 7.18 | Export .cptext... | Icon button | `TextPresetBrowser.qml:356` |
|   | 7.19 | Delete preset | Icon button | `TextPresetBrowser.qml:369` |

## 8. Stock browser

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 8.1 | Videos / Pictures | Choice bar | `StockBrowser.qml:23` |
|   | 8.2 | Search pictures... / Search videos... | Text field | `StockBrowser.qml:33` |
|   | 8.3 | Stock categories | Filter chips | `StockBrowser.qml:40` |
|   | 8.4 | Stock cards | Click or drag area | `StockBrowser.qml:94` |
|   | 8.5 | Only add to the project's media | Icon button | `StockBrowser.qml:126` |

### Library status line

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 8.6 | Cancel / Dismiss | Icon button | `LibraryStatus.qml:25` |

## 9. Images studio

### Edit, Retouch and Cutout

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 9.1 | Open a Picture | File window | `ImagePanel.qml:31` |
|   | 9.2 | Choose a Background Picture | File window | `ImagePanel.qml:38` |
|   | 9.3 | Save the Edited Picture | File window | `ImagePanel.qml:45` |
|   | 9.4 | Brush size | Slider | `ImagePanel.qml:101` |
|   | 9.5 | Open | Button | `ImagePanel.qml:129` |
|   | 9.6 | Edit / Retouch / Cutout / Design / Create | Choice bar | `ImagePanel.qml:140` |
|   | 9.7 | Cancel / Dismiss | Icon button | `ImagePanel.qml:185` |
|   | 9.8 | Back to the original picture | Icon button | `ImagePanel.qml:232` |
|   | 9.9 | Save this picture as a file | Icon button | `ImagePanel.qml:241` |
|   | 9.10 | Enhance | Card | `ImagePanel.qml:272` |
|   | 9.11 | Enhance automatically | Button | `ImagePanel.qml:277` |
|   | 9.12 | Light and color | Slider | `ImagePanel.qml:285` |
|   | 9.13 | Brighten shadows | Slider | `ImagePanel.qml:286` |
|   | 9.14 | Remove noise | Slider | `ImagePanel.qml:287` |
|   | 9.15 | Detail | Slider | `ImagePanel.qml:288` |
|   | 9.16 | Remove | Card | `ImagePanel.qml:290` |
|   | 9.17 | Remove objects | Button | `ImagePanel.qml:295` |
|   | 9.18 | Bring back all objects | Button | `ImagePanel.qml:303` |
|   | 9.19 | Remove all text | Switch | `ImagePanel.qml:311` |
|   | 9.20 | Size | Card | `ImagePanel.qml:321` |
|   | 9.21 | Original / 2x / 3x / 4x | Choice bar | `ImagePanel.qml:326` |
|   | 9.22 | Width | Text field | `ImagePanel.qml:343` |
|   | 9.23 | Height | Text field | `ImagePanel.qml:356` |
|   | 9.24 | Resize | Button | `ImagePanel.qml:363` |
|   | 9.25 | Face | Card | `ImagePanel.qml:373` |
|   | 9.26 | Smooth skin | Slider | `ImagePanel.qml:378` |
|   | 9.27 | Even skin tone | Slider | `ImagePanel.qml:379` |
|   | 9.28 | Brighten face | Slider | `ImagePanel.qml:380` |
|   | 9.29 | Whiten teeth | Slider | `ImagePanel.qml:381` |
|   | 9.30 | Brighten eyes | Slider | `ImagePanel.qml:382` |
|   | 9.31 | Larger eyes | Slider | `ImagePanel.qml:383` |
|   | 9.32 | Slimmer face | Slider | `ImagePanel.qml:384` |
|   | 9.33 | Body | Card | `ImagePanel.qml:386` |
|   | 9.34 | Slim | Slider | `ImagePanel.qml:391` |
|   | 9.35 | Waist | Slider | `ImagePanel.qml:392` |
|   | 9.36 | Shoulders | Slider | `ImagePanel.qml:393` |
|   | 9.37 | Leg length | Slider | `ImagePanel.qml:394` |
|   | 9.38 | Background | Card | `ImagePanel.qml:399` |
|   | 9.39 | Background mode (Original, Transparent, Color, ...) | Button | `ImagePanel.qml:414` |
|   | 9.40 | Top / Color | Color swatches | `ImagePanel.qml:429` |
|   | 9.41 | Bottom | Color swatches | `ImagePanel.qml:435` |
|   | 9.42 | Blur | Slider | `ImagePanel.qml:441` |
|   | 9.43 | Soft edge | Slider | `ImagePanel.qml:442` |
|   | 9.44 | Cut out | Card | `ImagePanel.qml:448` |
|   | 9.45 | Whole subject / Face only | Choice bar | `ImagePanel.qml:453` |
|   | 9.46 | Keep | Button | `ImagePanel.qml:468` |
|   | 9.47 | Drop | Button | `ImagePanel.qml:475` |
|   | 9.48 | Clear corrections | Button | `ImagePanel.qml:484` |

### Color row

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 9.49 | Color swatch | Click or drag area | `ImageColorRow.qml:34` |
|   | 9.50 | Color code | Text field | `ImageColorRow.qml:44` |

### Design

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 9.51 | Add Photos to the Design | File window | `ImageDesigns.qml:17` |
|   | 9.52 | Save the Design as a Picture | File window | `ImageDesigns.qml:24` |
|   | 9.53 | Design category or canvas chips | Click or drag area | `ImageDesigns.qml:58` |
|   | 9.54 | Design cards | Click or drag area | `ImageDesigns.qml:130` |
|   | 9.55 | Photos | Card | `ImageDesigns.qml:147` |
|   | 9.56 | Add photos ( / open) / Replace the selected photo | Button | `ImageDesigns.qml:152` |
|   | 9.57 | Photo slots | Click or drag area | `ImageDesigns.qml:190` |
|   | 9.58 | Spacing | Slider | `ImageDesigns.qml:201` |
|   | 9.59 | Round corners | Slider | `ImageDesigns.qml:212` |
|   | 9.60 | Texts | Card | `ImageDesigns.qml:225` |
|   | 9.61 | Text | Text field | `ImageDesigns.qml:232` |
|   | 9.62 | Colors | Card | `ImageDesigns.qml:256` |
|   | 9.63 | Color palettes | Click or drag area | `ImageDesigns.qml:285` |
|   | 9.64 | Save as picture | Card | `ImageDesigns.qml:298` |
|   | 9.65 | Canvas size / 2x / 3x | Choice bar | `ImageDesigns.qml:302` |
|   | 9.66 | Transparent background (PNG) | Switch | `ImageDesigns.qml:313` |
|   | 9.67 | Save picture | Button | `ImageDesigns.qml:318` |

### Create

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 9.68 | Describe the picture | Card | `ImageGenerator.qml:25` |
|   | 9.69 | A lighthouse at sunset, oil painting | Text box | `ImageGenerator.qml:33` |
|   | 9.70 | What should not be in it (optional) | Text field | `ImageGenerator.qml:52` |
|   | 9.71 | Square / Wide / Tall | Choice bar | `ImageGenerator.qml:57` |
|   | 9.72 | Number, to get the same picture again (optional) | Text field | `ImageGenerator.qml:67` |
|   | 9.73 | Create picture | Button | `ImageGenerator.qml:73` |
|   | 9.74 | Model | Card | `ImageGenerator.qml:85` |
|   | 9.75 | Installed models | Button | `ImageGenerator.qml:92` |
|   | 9.76 | Open folder | Button | `ImageGenerator.qml:111` |
|   | 9.77 | Look again | Button | `ImageGenerator.qml:119` |

## 10. Stickers and Effects browsers

### Stickers

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 10.1 | Import... | Button | `MediaBinPanel.qml:404` |
|   | 10.2 | Search stickers... | Text field | `MediaBinPanel.qml:414` |
|   | 10.3 | Sticker categories | Filter chips | `MediaBinPanel.qml:420` |
|   | 10.4 | Sticker cards | Click or drag area | `MediaBinPanel.qml:539` |
|   | 10.5 | Sticker favorite (heart) | Icon button | `MediaBinPanel.qml:549` |

### Effects: Filters, Video FX, Transitions

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 10.6 | Filters / Video FX / Transitions | Choice bar | `MediaBinPanel.qml:573` |
|   | 10.7 | Search effects | Text field | `MediaBinPanel.qml:601` |
|   | 10.8 | Clear search | Icon button | `MediaBinPanel.qml:628` |
|   | 10.9 | Remove filter | Button | `MediaBinPanel.qml:663` |
|   | 10.10 | Intensity | Slider | `MediaBinPanel.qml:671` |
|   | 10.11 | Filter categories | Filter chips | `MediaBinPanel.qml:684` |
|   | 10.12 | Filter cards | Click or drag area | `MediaBinPanel.qml:772` |
|   | 10.13 | Filter favorite (heart) | Icon button | `MediaBinPanel.qml:782` |
|   | 10.14 | Video FX categories | Filter chips | `MediaBinPanel.qml:802` |
|   | 10.15 | Video FX cards | Click or drag area | `MediaBinPanel.qml:958` |
|   | 10.16 | Video FX favorite (heart) | Icon button | `MediaBinPanel.qml:968` |
|   | 10.17 | Transition categories | Filter chips | `MediaBinPanel.qml:999` |
|   | 10.18 | Dismiss | Icon button | `MediaBinPanel.qml:1024` |
|   | 10.19 | Import .cptran... | Button | `MediaBinPanel.qml:1032` |
|   | 10.20 | Transition cards | Click or drag area | `MediaBinPanel.qml:1082` |
|   | 10.21 | Transition favorite (heart) | Icon button | `MediaBinPanel.qml:1117` |
|   | 10.22 | Export .cptran... | Icon button | `MediaBinPanel.qml:1134` |
|   | 10.23 | Delete preset | Icon button | `MediaBinPanel.qml:1144` |

### Delete transition preset dialog

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 10.24 | Delete transition preset | Popup | `MediaBinPanel.qml:86` |
|   | 10.25 | Cancel | Button | `MediaBinPanel.qml:132` |
|   | 10.26 | Delete | Button | `MediaBinPanel.qml:137` |

## 11. Captions

### Captions panel

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 11.1 | Select Local Whisper GGML Model (.bin) | File window | `CaptionsPanel.qml:28` |
|   | 11.2 | Import Subtitles (.srt / .vtt) | File window | `CaptionsPanel.qml:35` |
|   | 11.3 | Import Subtitles in Another Language (.srt / .vtt) | File window | `CaptionsPanel.qml:42` |
|   | 11.4 | Export SubRip Subtitles (.srt) | File window | `CaptionsPanel.qml:49` |
|   | 11.5 | Export WebVTT Subtitles (.vtt) | File window | `CaptionsPanel.qml:57` |
|   | 11.6 | Export Transcript (.txt) | File window | `CaptionsPanel.qml:65` |
|   | 11.7 | Multi-line text box | Text box | `CaptionsPanel.qml:103` |
|   | 11.8 | Create / Edit / Style / Translate / Voice | Choice bar | `CaptionsPanel.qml:170` |
|   | 11.9 | Cancel | Icon button | `CaptionsPanel.qml:203` |
|   | 11.10 | Auto Captions (Whisper) | Card | `CaptionsPanel.qml:218` |
|   | 11.11 | Whisper model | Drop-down | `CaptionsPanel.qml:237` |
|   | 11.12 | Select local Whisper .bin model file | Icon button | `CaptionsPanel.qml:249` |
|   | 11.13 | Spoken language | Drop-down | `CaptionsPanel.qml:263` |
|   | 11.14 | Whole timeline / Selected clip | Choice bar | `CaptionsPanel.qml:275` |
|   | 11.15 | Generate Auto Captions | Button | `CaptionsPanel.qml:286` |
|   | 11.16 | Type a Caption | Card | `CaptionsPanel.qml:296` |
|   | 11.17 | Text at the playhead | Text field | `CaptionsPanel.qml:302` |
|   | 11.18 | Add | Button | `CaptionsPanel.qml:308` |
|   | 11.19 | Song Lyrics | Card | `CaptionsPanel.qml:318` |
|   | 11.20 | Sync Lyrics to Selected Song / Find Lyrics in Selected Song | Button | `CaptionsPanel.qml:325` |
|   | 11.21 | Subtitle Files | Card | `CaptionsPanel.qml:335` |
|   | 11.22 | Import .srt / .vtt | Button | `CaptionsPanel.qml:338` |
|   | 11.23 | Both / Original / Translation | Choice bar | `CaptionsPanel.qml:344` |
|   | 11.24 | Word times in .vtt | Switch | `CaptionsPanel.qml:356` |
|   | 11.25 | Save .srt | Button | `CaptionsPanel.qml:365` |
|   | 11.26 | Save .vtt | Button | `CaptionsPanel.qml:366` |
|   | 11.27 | Save .txt | Button | `CaptionsPanel.qml:367` |
|   | 11.28 | Captions / Transcript | Choice bar | `CaptionsPanel.qml:379` |
|   | 11.29 | Timing | Card | `CaptionsPanel.qml:390` |
|   | 11.30 | Shift amount buttons | Button | `CaptionsPanel.qml:403` |
|   | 11.31 | Shift only captions after the playhead | Switch | `CaptionsPanel.qml:412` |
|   | 11.32 | Shift captions by a step | Button | `CaptionsPanel.qml:423` |
|   | 11.33 | First one here | Button | `CaptionsPanel.qml:436` |
|   | 11.34 | Last one here | Button | `CaptionsPanel.qml:444` |
|   | 11.35 | Sync to Speech | Button | `CaptionsPanel.qml:453` |
|   | 11.36 | Subtitle Style | Card | `CaptionsPanel.qml:483` |
|   | 11.37 | Scroll the looks with the mouse wheel | Mouse wheel | `CaptionsPanel.qml:498` |
|   | 11.38 | Caption look cards | Click or drag area | `CaptionsPanel.qml:536` |
|   | 11.39 | Size | Slider | `CaptionsPanel.qml:547` |
|   | 11.40 | Top / Middle / Bottom | Choice bar | `CaptionsPanel.qml:554` |
|   | 11.41 | Spoken Word | Card | `CaptionsPanel.qml:567` |
|   | 11.42 | Highlight | Switch | `CaptionsPanel.qml:573` |
|   | 11.43 | Pill | Switch | `CaptionsPanel.qml:578` |
|   | 11.44 | Spoken word color | Color swatches | `CaptionsPanel.qml:585` |
|   | 11.45 | Keywords | Card | `CaptionsPanel.qml:593` |
|   | 11.46 | Words or phrases, separated by commas | Text field | `CaptionsPanel.qml:600` |
|   | 11.47 | Apply | Button | `CaptionsPanel.qml:611` |
|   | 11.48 | Suggest Keywords | Button | `CaptionsPanel.qml:616` |
|   | 11.49 | Show keywords | Switch | `CaptionsPanel.qml:627` |
|   | 11.50 | Keyword color | Color swatches | `CaptionsPanel.qml:633` |
|   | 11.51 | Keyword size | Slider | `CaptionsPanel.qml:639` |
|   | 11.52 | Translate Captions | Card | `CaptionsPanel.qml:661` |
|   | 11.53 | Translation model | Drop-down | `CaptionsPanel.qml:666` |
|   | 11.54 | Target language | Drop-down | `CaptionsPanel.qml:679` |
|   | 11.55 | Translate | Button | `CaptionsPanel.qml:698` |
|   | 11.56 | Open this folder | Icon button | `CaptionsPanel.qml:720` |
|   | 11.57 | Look for models again | Icon button | `CaptionsPanel.qml:726` |
|   | 11.58 | Other Ways | Card | `CaptionsPanel.qml:735` |
|   | 11.59 | Translate Speech to English | Button | `CaptionsPanel.qml:738` |
|   | 11.60 | Import Translated Subtitles | Button | `CaptionsPanel.qml:745` |
|   | 11.61 | Bilingual Captions | Card | `CaptionsPanel.qml:756` |
|   | 11.62 | Both / Original / Translation | Choice bar | `CaptionsPanel.qml:760` |
|   | 11.63 | 2nd size | Slider | `CaptionsPanel.qml:771` |
|   | 11.64 | Second language color | Color swatches | `CaptionsPanel.qml:781` |
|   | 11.65 | Remove Translations | Button | `CaptionsPanel.qml:787` |
|   | 11.66 | Voice | Card | `CaptionsPanel.qml:802` |
|   | 11.67 | Voice | Drop-down | `CaptionsPanel.qml:806` |
|   | 11.68 | Speed | Slider | `CaptionsPanel.qml:819` |
|   | 11.69 | Pitch | Slider | `CaptionsPanel.qml:826` |
|   | 11.70 | Text to Speech | Card | `CaptionsPanel.qml:836` |
|   | 11.71 | Add captions too | Switch | `CaptionsPanel.qml:843` |
|   | 11.72 | Stop / Listen | Button | `CaptionsPanel.qml:855` |
|   | 11.73 | Add at Playhead | Button | `CaptionsPanel.qml:861` |
|   | 11.74 | Read the Captions Aloud | Card | `CaptionsPanel.qml:872` |
|   | 11.75 | Read the translation | Switch | `CaptionsPanel.qml:876` |
|   | 11.76 | Create Narration | Button | `CaptionsPanel.qml:882` |
|   | 11.77 | Cancel | Icon button | `CaptionsPanel.qml:901` |

### Caption list

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 11.78 | Go to this caption | Icon button | `CaptionCueList.qml:68` |
|   | 11.79 | Caption start time | Time field | `CaptionCueList.qml:76` |
|   | 11.80 | Caption end time | Time field | `CaptionCueList.qml:83` |
|   | 11.81 | Merge with the next caption | Icon button | `CaptionCueList.qml:91` |
|   | 11.82 | Delete this caption | Icon button | `CaptionCueList.qml:99` |
|   | 11.83 | Caption text | Text field | `CaptionCueList.qml:108` |
|   | 11.84 | Translation | Text field | `CaptionCueList.qml:118` |

### Transcript

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 11.85 | Cut from video | Button | `CaptionTranscript.qml:77` |
|   | 11.86 | Unmark / Highlight | Button | `CaptionTranscript.qml:88` |
|   | 11.87 | Split | Button | `CaptionTranscript.qml:96` |
|   | 11.88 | Remove fillers ( / No fillers | Button | `CaptionTranscript.qml:109` |
|   | 11.89 | Shorten pauses ( / No long pauses | Button | `CaptionTranscript.qml:118` |
|   | 11.90 | Click a word (Shift+click for a range) | Click area | `CaptionTranscript.qml:195` |
|   | 11.91 | Word start time | Time field | `CaptionTranscript.qml:220` |
|   | 11.92 | Word end time | Time field | `CaptionTranscript.qml:224` |

## 12. Templates

### Templates browser

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 12.1 | Import CutPro Template (.cptpl) | File window | `TemplateBrowser.qml:39` |
|   | 12.2 | Import | Button | `TemplateBrowser.qml:60` |
|   | 12.3 | Save | Button | `TemplateBrowser.qml:68` |
|   | 12.4 | Active Slots ( | Card | `TemplateBrowser.qml:79` |
|   | 12.5 | Trim / Speed | Choice bar | `TemplateBrowser.qml:89` |
|   | 12.6 | Fill from media | Button | `TemplateBrowser.qml:119` |
|   | 12.7 | Fill with samples | Button | `TemplateBrowser.qml:131` |
|   | 12.8 | Add its music: | Button | `TemplateBrowser.qml:143` |
|   | 12.9 | Drop media on a slot | Drop area | `TemplateBrowser.qml:178` |
|   | 12.10 | Replace | Button | `TemplateBrowser.qml:224` |
|   | 12.11 | Search templates... | Text field | `TemplateBrowser.qml:247` |
|   | 12.12 | Template categories | Filter chips | `TemplateBrowser.qml:253` |
|   | 12.13 | Template cards | Click or drag area | `TemplateBrowser.qml:304` |
|   | 12.14 | Add the matching music | Switch | `TemplateBrowser.qml:360` |

### Save as Template dialog

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 12.15 | Save as Template | Popup | `SaveTemplateDialog.qml:7` |
|   | 12.16 | Export CutPro Template (.cptpl) | File window | `SaveTemplateDialog.qml:55` |
|   | 12.17 | Close | Icon button | `SaveTemplateDialog.qml:118` |
|   | 12.18 | e.g. Fast Promo Opener | Text field | `SaveTemplateDialog.qml:147` |
|   | 12.19 | Category | Drop-down | `SaveTemplateDialog.qml:167` |
|   | 12.20 | Optional usage notes or style summary... | Text field | `SaveTemplateDialog.qml:189` |
|   | 12.21 | Replaceable clip switches | Switch | `SaveTemplateDialog.qml:256` |
|   | 12.22 | Export .cptpl... | Button | `SaveTemplateDialog.qml:291` |
|   | 12.23 | Cancel | Button | `SaveTemplateDialog.qml:300` |
|   | 12.24 | Save Template | Button | `SaveTemplateDialog.qml:306` |

## 13. Inspector: no selection, Basic and Speed

### Sequence details and tab bar

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 13.1 | Canvas Format | Card | `InspectorPanel.qml:114` |
|   | 13.2 | Canvas format buttons (16:9 HD, 9:16 Reels, 1:1 Square, 4:5 Social) | Button | `InspectorPanel.qml:142` |
|   | 13.3 | Blurred Canvas Backdrop | Switch | `InspectorPanel.qml:155` |
|   | 13.4 | Quick Shortcuts | Card | `InspectorPanel.qml:165` |
|   | 13.5 | Open | Button | `InspectorPanel.qml:282` |
|   | 13.6 | Inspector tabs (Basic, Anim, Color, FX, Mask, Speed, Audio, Text) | Click or drag area | `InspectorPanel.qml:359` |

### Basic tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 13.7 | Transform & Compositing | Card | `InspectorBasicTab.qml:15` |
|   | 13.8 | Toggle Keyframe Curve Editor (Shift+K) | Icon button | `InspectorBasicTab.qml:21` |
|   | 13.9 | Reset Transform & Crop | Icon button | `InspectorBasicTab.qml:29` |
|   | 13.10 | Blend mode | Drop-down | `InspectorBasicTab.qml:50` |
|   | 13.11 | Flip H | Button | `InspectorBasicTab.qml:76` |
|   | 13.12 | Flip V | Button | `InspectorBasicTab.qml:88` |
|   | 13.13 | Scale | Slider | `InspectorBasicTab.qml:101` |
|   | 13.14 | Pos X | Slider | `InspectorBasicTab.qml:122` |
|   | 13.15 | Pos Y | Slider | `InspectorBasicTab.qml:135` |
|   | 13.16 | Rotation | Slider | `InspectorBasicTab.qml:155` |
|   | 13.17 | Opacity | Slider | `InspectorBasicTab.qml:169` |
|   | 13.18 | Motion Blur | Card | `InspectorBasicTab.qml:186` |
|   | 13.19 | Motion Blur on or off | Switch | `InspectorBasicTab.qml:193` |
|   | 13.20 | Shutter Angle | Slider | `InspectorBasicTab.qml:199` |
|   | 13.21 | 4x / 8x / 12x / 16x | Choice bar | `InspectorBasicTab.qml:223` |
|   | 13.22 | Crop | Card | `InspectorBasicTab.qml:241` |
|   | 13.23 | Left | Slider | `InspectorBasicTab.qml:253` |
|   | 13.24 | Right | Slider | `InspectorBasicTab.qml:267` |
|   | 13.25 | Top | Slider | `InspectorBasicTab.qml:281` |
|   | 13.26 | Bottom | Slider | `InspectorBasicTab.qml:295` |

### Auto Reframe

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 13.27 | Auto Reframe | Card | `InspectorReframeCard.qml:7` |
|   | 13.28 | Auto Reframe on or off | Switch | `InspectorReframeCard.qml:18` |
|   | 13.29 | Auto / Face / Object | Choice bar | `InspectorReframeCard.qml:26` |
|   | 13.30 | Target shape (16:9, 9:16, 1:1, 4:5) | Button | `InspectorReframeCard.qml:49` |
|   | 13.31 | Stop / Start Following / Mark the Object / Reframe Again | Button | `InspectorReframeCard.qml:77` |
|   | 13.32 | All / Clips | Button | `InspectorReframeCard.qml:95` |
|   | 13.33 | Remove Auto Reframe | Icon button | `InspectorReframeCard.qml:103` |
|   | 13.34 | Smoothness | Slider | `InspectorReframeCard.qml:127` |
|   | 13.35 | Zoom | Slider | `InspectorReframeCard.qml:136` |
|   | 13.36 | Keep the Subject the Same Size | Switch | `InspectorReframeCard.qml:146` |

### Speed tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 13.37 | Freeze Frame Hold | Card | `InspectorSpeedTab.qml:16` |
|   | 13.38 | Speed & Time Remapping | Card | `InspectorSpeedTab.qml:32` |
|   | 13.39 | Constant / Speed Ramp | Choice bar | `InspectorSpeedTab.qml:48` |
|   | 13.40 | Speed | Slider | `InspectorSpeedTab.qml:65` |
|   | 13.41 | Speed buttons (0.25x, 0.5x, 1x, 2x, 4x, 10x) | Button | `InspectorSpeedTab.qml:117` |
|   | 13.42 | Ramp presets (Hero, Bullet, Montage, Jump, Flash In, Flash Out, Ease I/O, Reset 1x) | Button | `InspectorSpeedTab.qml:160` |
|   | 13.43 | Speed ramp graph | Click or drag area | `InspectorSpeedTab.qml:283` |
|   | 13.44 | Node | Button | `InspectorSpeedTab.qml:339` |
|   | 13.45 | Smooth | Button | `InspectorSpeedTab.qml:344` |
|   | 13.46 | Linear | Button | `InspectorSpeedTab.qml:349` |
|   | 13.47 | Delete Selected Ramp Node | Icon button | `InspectorSpeedTab.qml:354` |
|   | 13.48 | Preserve Pitch (WSOLA) | Switch | `InspectorSpeedTab.qml:380` |
|   | 13.49 | Reversed / Reverse | Button | `InspectorSpeedTab.qml:387` |
|   | 13.50 | Frame blending | Drop-down | `InspectorSpeedTab.qml:410` |

## 14. Inspector: Animation

### Anim tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 14.1 | In / Out / Combo / 3D | Choice bar | `InspectorAnimTab.qml:28` |
|   | 14.2 | Entry Animation | Card | `InspectorAnimTab.qml:43` |
|   | 14.3 | Reset All | Button | `InspectorAnimTab.qml:58` |
|   | 14.4 | Entry animation cards | Click or drag area | `InspectorAnimTab.qml:121` |
|   | 14.5 | In Duration | Slider | `InspectorAnimTab.qml:133` |
|   | 14.6 | Intensity | Slider | `InspectorAnimTab.qml:144` |
|   | 14.7 | Exit Animation | Card | `InspectorAnimTab.qml:159` |
|   | 14.8 | Reset All | Button | `InspectorAnimTab.qml:174` |
|   | 14.9 | Exit animation cards | Click or drag area | `InspectorAnimTab.qml:237` |
|   | 14.10 | Out Duration | Slider | `InspectorAnimTab.qml:249` |
|   | 14.11 | Intensity | Slider | `InspectorAnimTab.qml:260` |
|   | 14.12 | Combo & Camera Motion | Card | `InspectorAnimTab.qml:275` |
|   | 14.13 | Reset | Button | `InspectorAnimTab.qml:291` |
|   | 14.14 | Combo animation cards | Click or drag area | `InspectorAnimTab.qml:366` |
|   | 14.15 | Cycle / Pace | Slider | `InspectorAnimTab.qml:378` |
|   | 14.16 | Intensity | Slider | `InspectorAnimTab.qml:389` |
|   | 14.17 | 3D Camera & Perspective | Card | `InspectorAnimTab.qml:409` |
|   | 14.18 | 3D Zoom In | Button | `InspectorAnimTab.qml:418` |
|   | 14.19 | 3D Zoom Out | Button | `InspectorAnimTab.qml:427` |
|   | 14.20 | 3D Flip | Button | `InspectorAnimTab.qml:436` |
|   | 14.21 | Rotate X (Pitch) | Slider | `InspectorAnimTab.qml:446` |
|   | 14.22 | Rotate Y (Yaw) | Slider | `InspectorAnimTab.qml:459` |
|   | 14.23 | Perspective FOV | Slider | `InspectorAnimTab.qml:472` |
|   | 14.24 | Z Depth | Slider | `InspectorAnimTab.qml:482` |
|   | 14.25 | Reset 3D | Button | `InspectorAnimTab.qml:498` |
|   | 14.26 | Custom Motion Path | Card | `InspectorAnimTab.qml:510` |
|   | 14.27 | Show Motion Path on Viewport | Switch | `InspectorAnimTab.qml:515` |
|   | 14.28 | Add Point | Button | `InspectorAnimTab.qml:537` |
|   | 14.29 | Sticker Playback | Card | `InspectorAnimTab.qml:553` |
|   | 14.30 | Loop Animated Sticker | Switch | `InspectorAnimTab.qml:559` |
|   | 14.31 | Playback Rate | Slider | `InspectorAnimTab.qml:566` |

### Follow an Object

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 14.32 | Follow an Object | Card | `InspectorFollowCard.qml:7` |
|   | 14.33 | Stop / Start Following / Follow Something Else / Mark the Object | Button | `InspectorFollowCard.qml:34` |
|   | 14.34 | Stop Following | Icon button | `InspectorFollowCard.qml:51` |
|   | 14.35 | Grow and Shrink with It | Switch | `InspectorFollowCard.qml:66` |
|   | 14.36 | Turn with It | Switch | `InspectorFollowCard.qml:74` |
|   | 14.37 | Place on Top of It | Switch | `InspectorFollowCard.qml:82` |
|   | 14.38 | Smoothness | Slider | `InspectorFollowCard.qml:90` |

## 15. Inspector: Color

### Color tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 15.1 | Load .cube 3D LUT | File window | `InspectorColorTab.qml:35` |
|   | 15.2 | Input Color | Card | `InspectorColorTab.qml:43` |
|   | 15.3 | Input Color on or off | Switch | `InspectorColorTab.qml:50` |
|   | 15.4 | Reset Clip Input Color | Icon button | `InspectorColorTab.qml:61` |
|   | 15.5 | Input color profile | Drop-down | `InspectorColorTab.qml:71` |
|   | 15.6 | Input Exposure | Slider | `InspectorColorTab.qml:128` |
|   | 15.7 | Color Grading | Card | `InspectorColorTab.qml:149` |
|   | 15.8 | Color Grading on or off | Switch | `InspectorColorTab.qml:155` |
|   | 15.9 | Toggle Video Scopes (Alt+S) | Icon button | `InspectorColorTab.qml:159` |
|   | 15.10 | Reset All Color Grading | Icon button | `InspectorColorTab.qml:167` |
|   | 15.11 | Basic / Wheels / Curves / HSL / LUT | Choice bar | `InspectorColorTab.qml:177` |
|   | 15.12 | Analyzing... / Auto Color | Button | `InspectorColorTab.qml:199` |
|   | 15.13 | Exposure | Slider | `InspectorColorTab.qml:227` |
|   | 15.14 | Contrast | Slider | `InspectorColorTab.qml:237` |
|   | 15.15 | Highlights | Slider | `InspectorColorTab.qml:253` |
|   | 15.16 | Shadows | Slider | `InspectorColorTab.qml:261` |
|   | 15.17 | Whites | Slider | `InspectorColorTab.qml:269` |
|   | 15.18 | Blacks | Slider | `InspectorColorTab.qml:277` |
|   | 15.19 | Temp | Slider | `InspectorColorTab.qml:304` |
|   | 15.20 | Tint | Slider | `InspectorColorTab.qml:312` |
|   | 15.21 | Saturation | Slider | `InspectorColorTab.qml:320` |
|   | 15.22 | Vibrance | Slider | `InspectorColorTab.qml:328` |
|   | 15.23 | Sharpen | Slider | `InspectorColorTab.qml:349` |
|   | 15.24 | Reset All | Button | `InspectorColorTab.qml:381` |
|   | 15.25 | HSL color chips | Click or drag area | `InspectorColorTab.qml:441` |
|   | 15.26 | Reset This Color | Icon button | `InspectorColorTab.qml:469` |
|   | 15.27 | Hue | Slider | `InspectorColorTab.qml:479` |
|   | 15.28 | Saturation | Slider | `InspectorColorTab.qml:488` |
|   | 15.29 | Luma | Slider | `InspectorColorTab.qml:497` |
|   | 15.30 | Reset Wheel | Icon button | `InspectorColorTab.qml:559` |
|   | 15.31 | Color wheel disc | Click or drag area | `InspectorColorTab.qml:625` |
|   | 15.32 | Color wheel brightness | Slider | `InspectorColorTab.qml:655` |
|   | 15.33 | Luma Mix | Slider | `InspectorColorTab.qml:689` |
|   | 15.34 | Curve channel buttons | Click or drag area | `InspectorColorTab.qml:746` |
|   | 15.35 | Curve graph | Click or drag area | `InspectorColorTab.qml:837` |
|   | 15.36 | Reset Curve | Button | `InspectorColorTab.qml:909` |
|   | 15.37 | LUT on or off | Switch | `InspectorColorTab.qml:932` |
|   | 15.38 | Browse | Button | `InspectorColorTab.qml:947` |
|   | 15.39 | Clear LUT | Icon button | `InspectorColorTab.qml:956` |
|   | 15.40 | LUT Intensity | Slider | `InspectorColorTab.qml:966` |

### Color presets

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 15.41 | Presets | Card | `InspectorColorPresets.qml:8` |
|   | 15.42 | Import a preset (.cpcolor) | Icon button | `InspectorColorPresets.qml:19` |
|   | 15.43 | Save this clip's colors as a preset | Icon button | `InspectorColorPresets.qml:26` |
|   | 15.44 | Import Color Preset | File window | `InspectorColorPresets.qml:36` |
|   | 15.45 | Export Color Preset | File window | `InspectorColorPresets.qml:46` |
|   | 15.46 | Save Color Preset | Dialog | `InspectorColorPresets.qml:56` |
|   | 15.47 | Preset name | Text field | `InspectorColorPresets.qml:74` |
|   | 15.48 | Cancel | Button | `InspectorColorPresets.qml:85` |
|   | 15.49 | Save | Button | `InspectorColorPresets.qml:89` |
|   | 15.50 | Delete Preset | Dialog | `InspectorColorPresets.qml:98` |
|   | 15.51 | Cancel | Button | `InspectorColorPresets.qml:111` |
|   | 15.52 | Delete | Button | `InspectorColorPresets.qml:115` |
|   | 15.53 | Export... | Menu item | `InspectorColorPresets.qml:139` |
|   | 15.54 | Delete... | Menu item | `InspectorColorPresets.qml:146` |
|   | 15.55 | Built-in / My presets | Choice bar | `InspectorColorPresets.qml:162` |
|   | 15.56 | Color preset cards | Click or drag area | `InspectorColorPresets.qml:238` |
|   | 15.57 | My preset options | Icon button | `InspectorColorPresets.qml:250` |

### Match Color

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 15.58 | Match Color | Card | `InspectorColorMatch.qml:11` |
|   | 15.59 | Close Match Color | Icon button | `InspectorColorMatch.qml:20` |
|   | 15.60 | Choose Reference Picture | File window | `InspectorColorMatch.qml:30` |
|   | 15.61 | Match Color... | Button | `InspectorColorMatch.qml:42` |
|   | 15.62 | Timeline Clip / Still Picture | Choice bar | `InspectorColorMatch.qml:117` |
|   | 15.63 | Reference clip | Drop-down | `InspectorColorMatch.qml:144` |
|   | 15.64 | Reference Time | Slider | `InspectorColorMatch.qml:182` |
|   | 15.65 | Use Playhead Time | Icon button | `InspectorColorMatch.qml:193` |
|   | 15.66 | Reference picture | Drop-down | `InspectorColorMatch.qml:215` |
|   | 15.67 | Browse... / Choose Picture... | Button | `InspectorColorMatch.qml:248` |
|   | 15.68 | Showing Before / Show Before | Button | `InspectorColorMatch.qml:290` |
|   | 15.69 | Stop | Button | `InspectorColorMatch.qml:404` |
|   | 15.70 | Strength | Slider | `InspectorColorMatch.qml:415` |
|   | 15.71 | Protect skin tones | Switch | `InspectorColorMatch.qml:427` |
|   | 15.72 | Keep LUT, HSL and sharpen | Switch | `InspectorColorMatch.qml:435` |
|   | 15.73 | Cancel | Button | `InspectorColorMatch.qml:447` |
|   | 15.74 | Apply ( / Apply | Button | `InspectorColorMatch.qml:454` |

## 16. Inspector: FX

### FX tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 16.1 | Select Permissive ONNX Matting Model (.onnx) | File window | `InspectorFxTab.qml:18` |
|   | 16.2 | Select Chroma Key Screen Color | Color window | `InspectorFxTab.qml:26` |
|   | 16.3 | Video FX Stack | Card | `InspectorFxTab.qml:34` |
|   | 16.4 | Add a Video FX | Drop-down | `InspectorFxTab.qml:55` |
|   | 16.5 | Effect card in the stack | Card | `InspectorFxTab.qml:85` |
|   | 16.6 | FX on or off | Switch | `InspectorFxTab.qml:96` |
|   | 16.7 | Move FX Up in Stack | Icon button | `InspectorFxTab.qml:102` |
|   | 16.8 | Move FX Down in Stack | Icon button | `InspectorFxTab.qml:110` |
|   | 16.9 | Reset FX Defaults | Icon button | `InspectorFxTab.qml:118` |
|   | 16.10 | Remove FX from Stack | Icon button | `InspectorFxTab.qml:125` |
|   | 16.11 | Intensity | Slider | `InspectorFxTab.qml:141` |
|   | 16.12 | Speed | Slider | `InspectorFxTab.qml:156` |
|   | 16.13 | FX setting A (name depends on the effect) | Slider | `InspectorFxTab.qml:171` |
|   | 16.14 | FX setting B (name depends on the effect) | Slider | `InspectorFxTab.qml:186` |
|   | 16.15 | Visual Filter | Card | `InspectorFxTab.qml:206` |
|   | 16.16 | Filter on or off | Switch | `InspectorFxTab.qml:213` |
|   | 16.17 | Remove Filter | Icon button | `InspectorFxTab.qml:218` |
|   | 16.18 | Filter | Drop-down | `InspectorFxTab.qml:228` |
|   | 16.19 | Intensity | Slider | `InspectorFxTab.qml:246` |
|   | 16.20 | Chroma Key | Card | `InspectorFxTab.qml:257` |
|   | 16.21 | Chroma Key on or off | Switch | `InspectorFxTab.qml:263` |
|   | 16.22 | Reset Chroma Key | Icon button | `InspectorFxTab.qml:267` |
|   | 16.23 | Key color box | Click or drag area | `InspectorFxTab.qml:289` |
|   | 16.24 | Sampling... / Pick Screen | Button | `InspectorFxTab.qml:307` |
|   | 16.25 | Key color swatches | Click or drag area | `InspectorFxTab.qml:329` |
|   | 16.26 | Similarity | Slider | `InspectorFxTab.qml:348` |
|   | 16.27 | Smoothness | Slider | `InspectorFxTab.qml:354` |
|   | 16.28 | Despill | Slider | `InspectorFxTab.qml:360` |
|   | 16.29 | Feather | Slider | `InspectorFxTab.qml:366` |
|   | 16.30 | AI Cutout | Card | `InspectorFxTab.qml:376` |
|   | 16.31 | AI Cutout on or off | Switch | `InspectorFxTab.qml:391` |
|   | 16.32 | Cutout model | Drop-down | `InspectorFxTab.qml:401` |
|   | 16.33 | Choose a model file | Icon button | `InspectorFxTab.qml:416` |
|   | 16.34 | Compute device | Drop-down | `InspectorFxTab.qml:445` |
|   | 16.35 | Update | Button | `InspectorFxTab.qml:477` |
|   | 16.36 | Cancel ( / Regenerate Matte / Generate AI Matte | Button | `InspectorFxTab.qml:491` |
|   | 16.37 | Clear Cached Matte | Icon button | `InspectorFxTab.qml:507` |
|   | 16.38 | Feather | Slider | `InspectorFxTab.qml:528` |
|   | 16.39 | Choke / Expand | Slider | `InspectorFxTab.qml:534` |
|   | 16.40 | Invert Matte (Keep Background) | Switch | `InspectorFxTab.qml:542` |
|   | 16.41 | Stabilization & Scene Cuts | Card | `InspectorFxTab.qml:559` |
|   | 16.42 | Stabilization on or off | Switch | `InspectorFxTab.qml:566` |
|   | 16.43 | Cancel Stabilize / Re-Analyze Shake / Stabilize Clip | Button | `InspectorFxTab.qml:577` |
|   | 16.44 | Clear Stabilization Data | Icon button | `InspectorFxTab.qml:593` |
|   | 16.45 | Smoothness | Slider | `InspectorFxTab.qml:614` |
|   | 16.46 | Max Auto-Crop | Slider | `InspectorFxTab.qml:623` |
|   | 16.47 | Mirror Borders (Zero Zoom) | Switch | `InspectorFxTab.qml:633` |
|   | 16.48 | Stop Scene Scan / Auto Detect & Split Scenes | Button | `InspectorFxTab.qml:642` |
|   | 16.49 | Scene Cut Threshold | Slider | `InspectorFxTab.qml:655` |

### Retouch & Makeup

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 16.50 | Retouch & Makeup | Card | `InspectorBeautyCard.qml:8` |
|   | 16.51 | Select Makeup Shade | Color window | `InspectorBeautyCard.qml:20` |
|   | 16.52 | Retouch & Makeup on or off | Switch | `InspectorBeautyCard.qml:34` |
|   | 16.53 | Reset Retouch & Makeup | Icon button | `InspectorBeautyCard.qml:39` |
|   | 16.54 | Stop / Re-analyze Faces / Find & Follow Faces | Button | `InspectorBeautyCard.qml:54` |
|   | 16.55 | Clear Face Tracks | Icon button | `InspectorBeautyCard.qml:70` |
|   | 16.56 | Face to edit | Drop-down | `InspectorBeautyCard.qml:88` |
|   | 16.57 | Face | Card | `InspectorBeautyCard.qml:124` |
|   | 16.58 | Smooth Skin | Slider | `InspectorBeautyCard.qml:138` |
|   | 16.59 | Even Tone | Slider | `InspectorBeautyCard.qml:146` |
|   | 16.60 | Brighten Skin | Slider | `InspectorBeautyCard.qml:154` |
|   | 16.61 | Dark Circles | Slider | `InspectorBeautyCard.qml:162` |
|   | 16.62 | Brighter Eyes | Slider | `InspectorBeautyCard.qml:170` |
|   | 16.63 | Whiter Teeth | Slider | `InspectorBeautyCard.qml:178` |
|   | 16.64 | Slim Face | Slider | `InspectorBeautyCard.qml:186` |
|   | 16.65 | Eye Size | Slider | `InspectorBeautyCard.qml:194` |
|   | 16.66 | Nose Size | Slider | `InspectorBeautyCard.qml:202` |
|   | 16.67 | Makeup | Card | `InspectorBeautyCard.qml:215` |
|   | 16.68 | Makeup preset | Drop-down | `InspectorBeautyCard.qml:222` |
|   | 16.69 | Lipstick color | Click or drag area | `InspectorBeautyCard.qml:257` |
|   | 16.70 | Lipstick | Slider | `InspectorBeautyCard.qml:266` |
|   | 16.71 | Blush color | Click or drag area | `InspectorBeautyCard.qml:284` |
|   | 16.72 | Blush | Slider | `InspectorBeautyCard.qml:293` |
|   | 16.73 | Eye shadow color | Click or drag area | `InspectorBeautyCard.qml:311` |
|   | 16.74 | Eye Shadow | Slider | `InspectorBeautyCard.qml:320` |
|   | 16.75 | Eyebrow color | Click or drag area | `InspectorBeautyCard.qml:338` |
|   | 16.76 | Eyebrows | Slider | `InspectorBeautyCard.qml:347` |
|   | 16.77 | Body | Card | `InspectorBeautyCard.qml:361` |
|   | 16.78 | Slim Body | Slider | `InspectorBeautyCard.qml:402` |
|   | 16.79 | Slim Waist | Slider | `InspectorBeautyCard.qml:410` |
|   | 16.80 | Longer Legs | Slider | `InspectorBeautyCard.qml:418` |
|   | 16.81 | Shoulders | Slider | `InspectorBeautyCard.qml:426` |

### Relight

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 16.82 | Relight | Card | `InspectorRelightCard.qml:9` |
|   | 16.83 | Select Light Color | Color window | `InspectorRelightCard.qml:18` |
|   | 16.84 | Relight on or off | Switch | `InspectorRelightCard.qml:26` |
|   | 16.85 | Reset Relight | Icon button | `InspectorRelightCard.qml:31` |
|   | 16.86 | Light position pad | Click or drag area | `InspectorRelightCard.qml:98` |
|   | 16.87 | Strength | Slider | `InspectorRelightCard.qml:124` |
|   | 16.88 | Strength keyframe | Icon button | `InspectorRelightCard.qml:134` |
|   | 16.89 | Light X | Slider | `InspectorRelightCard.qml:154` |
|   | 16.90 | Light Y | Slider | `InspectorRelightCard.qml:163` |
|   | 16.91 | Position keyframe | Icon button | `InspectorRelightCard.qml:173` |
|   | 16.92 | Light color | Click or drag area | `InspectorRelightCard.qml:200` |
|   | 16.93 | Light color swatches | Click or drag area | `InspectorRelightCard.qml:228` |
|   | 16.94 | Size | Slider | `InspectorRelightCard.qml:244` |
|   | 16.95 | Softness | Slider | `InspectorRelightCard.qml:252` |
|   | 16.96 | Ambient | Slider | `InspectorRelightCard.qml:260` |
|   | 16.97 | Subject Focus | Slider | `InspectorRelightCard.qml:268` |

### Remove Object

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 16.98 | Remove Object | Card | `InspectorObjectRemovalCard.qml:7` |
|   | 16.99 | Remove Object on or off | Switch | `InspectorObjectRemovalCard.qml:36` |
|   | 16.100 | Box / Brush | Choice bar | `InspectorObjectRemovalCard.qml:44` |
|   | 16.101 | Brush Size | Slider | `InspectorObjectRemovalCard.qml:56` |
|   | 16.102 | Done Marking / Edit Mark / Mark Object | Button | `InspectorObjectRemovalCard.qml:86` |
|   | 16.103 | Follow | Button | `InspectorObjectRemovalCard.qml:101` |
|   | 16.104 | Previous Marked Frame | Icon button | `InspectorObjectRemovalCard.qml:118` |
|   | 16.105 | Next Marked Frame | Icon button | `InspectorObjectRemovalCard.qml:141` |
|   | 16.106 | Remove Correction on This Frame | Icon button | `InspectorObjectRemovalCard.qml:150` |
|   | 16.107 | Edge Blend | Slider | `InspectorObjectRemovalCard.qml:187` |
|   | 16.108 | Use LaMa Model for Unseen Areas | Switch | `InspectorObjectRemovalCard.qml:201` |
|   | 16.109 | Quick Preview | Button | `InspectorObjectRemovalCard.qml:215` |
|   | 16.110 | Continue / Rebuild / Rebuild Clip / Remove Object | Button | `InspectorObjectRemovalCard.qml:225` |
|   | 16.111 | Clear Object Removal | Icon button | `InspectorObjectRemovalCard.qml:240` |
|   | 16.112 | Stop | Button | `InspectorObjectRemovalCard.qml:250` |

### Flicker and Noise

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 16.113 | Flicker and Noise | Card | `InspectorCleanupCard.qml:7` |
|   | 16.114 | Remove Flicker | Switch | `InspectorCleanupCard.qml:17` |
|   | 16.115 | Stop | Button | `InspectorCleanupCard.qml:26` |
|   | 16.116 | Flicker Strength | Slider | `InspectorCleanupCard.qml:42` |
|   | 16.117 | Reduce Noise | Slider | `InspectorCleanupCard.qml:53` |

## 17. Inspector: Mask

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 17.1 | Bezier & Shape Masks | Card | `InspectorMaskTab.qml:15` |
|   | 17.2 | Rect | Button | `InspectorMaskTab.qml:36` |
|   | 17.3 | Ellipse | Button | `InspectorMaskTab.qml:46` |
|   | 17.4 | Done / Pen | Button | `InspectorMaskTab.qml:56` |
|   | 17.5 | Add 4-Point Editable Polygon Mask | Icon button | `InspectorMaskTab.qml:71` |
|   | 17.6 | Transform / Mask Edit / Tracker ROI | Choice bar | `InspectorMaskTab.qml:82` |
|   | 17.7 | Mask list | Click or drag area | `InspectorMaskTab.qml:113` |
|   | 17.8 | Mask on or off | Switch | `InspectorMaskTab.qml:128` |
|   | 17.9 | Move Up | Icon button | `InspectorMaskTab.qml:162` |
|   | 17.10 | Move Down | Icon button | `InspectorMaskTab.qml:172` |
|   | 17.11 | Duplicate Mask | Icon button | `InspectorMaskTab.qml:182` |
|   | 17.12 | Delete Mask | Icon button | `InspectorMaskTab.qml:189` |
|   | 17.13 | Mask name | Text field | `InspectorMaskTab.qml:212` |
|   | 17.14 | Invert | Switch | `InspectorMaskTab.qml:219` |
|   | 17.15 | Closed | Switch | `InspectorMaskTab.qml:225` |
|   | 17.16 | Mask mode | Drop-down | `InspectorMaskTab.qml:244` |
|   | 17.17 | Previous shape keyframe | Icon button | `InspectorMaskTab.qml:280` |
|   | 17.18 | Toggle Mask Shape Keyframe | Icon button | `InspectorMaskTab.qml:287` |
|   | 17.19 | Next shape keyframe | Icon button | `InspectorMaskTab.qml:298` |
|   | 17.20 | Feather | Slider | `InspectorMaskTab.qml:307` |
|   | 17.21 | Expansion | Slider | `InspectorMaskTab.qml:325` |
|   | 17.22 | Opacity | Slider | `InspectorMaskTab.qml:337` |
|   | 17.23 | Motion Tracker | Card | `InspectorMaskTab.qml:353` |
|   | 17.24 | Track Mask / Attach Clip | Choice bar | `InspectorMaskTab.qml:368` |
|   | 17.25 | Clip to attach | Drop-down | `InspectorMaskTab.qml:379` |
|   | 17.26 | What to track | Drop-down | `InspectorMaskTab.qml:397` |
|   | 17.27 | Snap ROI | Button | `InspectorMaskTab.qml:405` |
|   | 17.28 | Track backwards | Button | `InspectorMaskTab.qml:423` |
|   | 17.29 | -1f | Button | `InspectorMaskTab.qml:434` |
|   | 17.30 | +1f | Button | `InspectorMaskTab.qml:442` |
|   | 17.31 | Track forwards | Button | `InspectorMaskTab.qml:450` |
|   | 17.32 | Stop | Button | `InspectorMaskTab.qml:462` |
|   | 17.33 | Reset Track | Icon button | `InspectorMaskTab.qml:470` |

## 18. Inspector: Audio

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 18.1 | Save Clip Audio | File window | `InspectorAudioTab.qml:40` |
|   | 18.2 | Sound on Linked Clip | Card | `InspectorAudioTab.qml:50` |
|   | 18.3 | Select audio clip | Button | `InspectorAudioTab.qml:61` |
|   | 18.4 | Detach audio | Button | `InspectorAudioTab.qml:68` |
|   | 18.5 | Clip Audio | Card | `InspectorAudioTab.qml:85` |
|   | 18.6 | Mute | Switch | `InspectorAudioTab.qml:92` |
|   | 18.7 | Volume (Gain) | Slider | `InspectorAudioTab.qml:99` |
|   | 18.8 | Stereo Pan | Slider | `InspectorAudioTab.qml:113` |
|   | 18.9 | Fade In | Slider | `InspectorAudioTab.qml:132` |
|   | 18.10 | Fade Out | Slider | `InspectorAudioTab.qml:143` |
|   | 18.11 | Open Track Mixer, EQ & Ducking | Button | `InspectorAudioTab.qml:157` |
|   | 18.12 | Voice and Noise | Card | `InspectorAudioTab.qml:169` |
|   | 18.13 | Reduce noise | Switch | `InspectorAudioTab.qml:174` |
|   | 18.14 | Spectral Noise Reduction | Slider | `InspectorAudioTab.qml:179` |
|   | 18.15 | Enhance voice | Switch | `InspectorAudioTab.qml:187` |
|   | 18.16 | Enhancement | Slider | `InspectorAudioTab.qml:192` |
|   | 18.17 | Full sound / Voice only / No voice | Choice bar | `InspectorAudioTab.qml:202` |
|   | 18.18 | Separation | Slider | `InspectorAudioTab.qml:213` |
|   | 18.19 | Split into vocal and music clips | Button | `InspectorAudioTab.qml:220` |
|   | 18.20 | Voice Changer | Card | `InspectorAudioTab.qml:231` |
|   | 18.21 | Voice characters | Button | `InspectorAudioTab.qml:241` |
|   | 18.22 | Pitch | Slider | `InspectorAudioTab.qml:252` |
|   | 18.23 | Effect Amount | Slider | `InspectorAudioTab.qml:261` |
|   | 18.24 | Tone and Loudness | Card | `InspectorAudioTab.qml:271` |
|   | 18.25 | Bass | Slider | `InspectorAudioTab.qml:276` |
|   | 18.26 | Mid | Slider | `InspectorAudioTab.qml:277` |
|   | 18.27 | Treble | Slider | `InspectorAudioTab.qml:278` |
|   | 18.28 | Loudness target | Drop-down | `InspectorAudioTab.qml:285` |
|   | 18.29 | Normalize | Button | `InspectorAudioTab.qml:292` |
|   | 18.30 | Remove normalization | Icon button | `InspectorAudioTab.qml:305` |
|   | 18.31 | Beats | Card | `InspectorAudioTab.qml:316` |
|   | 18.32 | Find beats | Button | `InspectorAudioTab.qml:330` |
|   | 18.33 | Tap ( / Tap beat | Button | `InspectorAudioTab.qml:337` |
|   | 18.34 | Apply | Button | `InspectorAudioTab.qml:344` |
|   | 18.35 | Remove beats | Icon button | `InspectorAudioTab.qml:351` |
|   | 18.36 | Beat spacing | Drop-down | `InspectorAudioTab.qml:360` |
|   | 18.37 | Cut at beats | Button | `InspectorAudioTab.qml:372` |
|   | 18.38 | Fit to beats | Button | `InspectorAudioTab.qml:382` |
|   | 18.39 | Clip Actions | Card | `InspectorAudioTab.qml:396` |
|   | 18.40 | Detach audio | Button | `InspectorAudioTab.qml:406` |
|   | 18.41 | Merge / clips / Merge clips | Button | `InspectorAudioTab.qml:413` |
|   | 18.42 | Save audio as WAV... | Button | `InspectorAudioTab.qml:421` |

## 19. Inspector: Text

### Text tab

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 19.1 | Select Text Style Color | Color window | `InspectorTextTab.qml:20` |
|   | 19.2 | Own color (color window) | Click or drag area | `InspectorTextTab.qml:98` |
|   | 19.3 | Typography | Card | `InspectorTextTab.qml:112` |
|   | 19.4 | Text content | Text box | `InspectorTextTab.qml:117` |
|   | 19.5 | Font | Drop-down | `InspectorTextTab.qml:143` |
|   | 19.6 | Bold (B) | Button | `InspectorTextTab.qml:150` |
|   | 19.7 | Italic (I) | Button | `InspectorTextTab.qml:157` |
|   | 19.8 | Left / Center / Right | Choice bar | `InspectorTextTab.qml:175` |
|   | 19.9 | Font Size | Slider | `InspectorTextTab.qml:187` |
|   | 19.10 | Spacing | Slider | `InspectorTextTab.qml:201` |
|   | 19.11 | Line Height | Slider | `InspectorTextTab.qml:209` |
|   | 19.12 | Fill color | Color swatches | `InspectorTextTab.qml:227` |
|   | 19.13 | Gradient | Switch | `InspectorTextTab.qml:236` |
|   | 19.14 | Gradient color | Color swatches | `InspectorTextTab.qml:237` |
|   | 19.15 | Gradient Angle | Slider | `InspectorTextTab.qml:243` |
|   | 19.16 | Second Line Style | Switch | `InspectorTextTab.qml:254` |
|   | 19.17 | Second line color | Color swatches | `InspectorTextTab.qml:255` |
|   | 19.18 | Relative Size | Slider | `InspectorTextTab.qml:266` |
|   | 19.19 | Spacing | Slider | `InspectorTextTab.qml:273` |
|   | 19.20 | Second Line Bold | Switch | `InspectorTextTab.qml:279` |
|   | 19.21 | Apply style to all captions | Button | `InspectorTextTab.qml:281` |
|   | 19.22 | Outline & Shadow | Card | `InspectorTextTab.qml:291` |
|   | 19.23 | Stroke | Switch | `InspectorTextTab.qml:297` |
|   | 19.24 | Stroke color | Color swatches | `InspectorTextTab.qml:303` |
|   | 19.25 | Stroke Width | Slider | `InspectorTextTab.qml:312` |
|   | 19.26 | Outer Outline | Switch | `InspectorTextTab.qml:325` |
|   | 19.27 | Outer outline color | Color swatches | `InspectorTextTab.qml:326` |
|   | 19.28 | Outline Width | Slider | `InspectorTextTab.qml:332` |
|   | 19.29 | Drop Shadow | Switch | `InspectorTextTab.qml:343` |
|   | 19.30 | Shadow color | Color swatches | `InspectorTextTab.qml:349` |
|   | 19.31 | Blur | Slider | `InspectorTextTab.qml:364` |
|   | 19.32 | Off X | Slider | `InspectorTextTab.qml:370` |
|   | 19.33 | Off Y | Slider | `InspectorTextTab.qml:376` |
|   | 19.34 | Background Box | Switch | `InspectorTextTab.qml:388` |
|   | 19.35 | Box color | Color swatches | `InspectorTextTab.qml:394` |
|   | 19.36 | Box Opacity | Slider | `InspectorTextTab.qml:410` |
|   | 19.37 | Radius | Slider | `InspectorTextTab.qml:416` |
|   | 19.38 | Pad X | Slider | `InspectorTextTab.qml:422` |
|   | 19.39 | Pad Y | Slider | `InspectorTextTab.qml:428` |
|   | 19.40 | 3D & Accent | Card | `InspectorTextTab.qml:437` |
|   | 19.41 | 3D Extrusion | Switch | `InspectorTextTab.qml:443` |
|   | 19.42 | Extrusion color | Color swatches | `InspectorTextTab.qml:444` |
|   | 19.43 | Depth | Slider | `InspectorTextTab.qml:455` |
|   | 19.44 | Angle | Slider | `InspectorTextTab.qml:460` |
|   | 19.45 | Bevel | Slider | `InspectorTextTab.qml:465` |
|   | 19.46 | Accent | Drop-down | `InspectorTextTab.qml:480` |
|   | 19.47 | Accent color | Color swatches | `InspectorTextTab.qml:491` |
|   | 19.48 | Thickness | Slider | `InspectorTextTab.qml:501` |
|   | 19.49 | Gap | Slider | `InspectorTextTab.qml:506` |
|   | 19.50 | Text Animation | Card | `InspectorTextTab.qml:514` |
|   | 19.51 | Animation type | Drop-down | `InspectorTextTab.qml:524` |
|   | 19.52 | Letters / Words / Lines | Choice bar | `InspectorTextTab.qml:533` |
|   | 19.53 | Cycle / Duration | Slider | `InspectorTextTab.qml:551` |
|   | 19.54 | Amount | Slider | `InspectorTextTab.qml:557` |
|   | 19.55 | Animate out at the end | Switch | `InspectorTextTab.qml:567` |
|   | 19.56 | Typing cursor | Switch | `InspectorTextTab.qml:572` |
|   | 19.57 | Highlight color | Color swatches | `InspectorTextTab.qml:578` |
|   | 19.58 | Word Pill | Switch | `InspectorTextTab.qml:586` |
|   | 19.59 | Word pill color | Color swatches | `InspectorTextTab.qml:587` |

### Font picker

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 19.60 | Font button | Button | `TextFontPicker.qml:8` |
|   | 19.61 | Import Fonts | File window | `TextFontPicker.qml:19` |
|   | 19.62 | Font list | Popup | `TextFontPicker.qml:27` |
|   | 19.63 | Search fonts... | Text field | `TextFontPicker.qml:60` |
|   | 19.64 | Import | Button | `TextFontPicker.qml:67` |
|   | 19.65 | Dismiss | Icon button | `TextFontPicker.qml:87` |
|   | 19.66 | Font rows | Click or drag area | `TextFontPicker.qml:124` |
|   | 19.67 | Remove from CutPro (your original file stays) | Icon button | `TextFontPicker.qml:154` |

## 20. Inspector: Transition

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 20.1 | Select Luma Matte Image | File window | `InspectorTransitionView.qml:18` |
|   | 20.2 | Import Transition Preset (.cptran) | File window | `InspectorTransitionView.qml:26` |
|   | 20.3 | Export Transition Preset (.cptran) | File window | `InspectorTransitionView.qml:34` |
|   | 20.4 | Select Transition Tint | Color window | `InspectorTransitionView.qml:46` |
|   | 20.5 | Save transition preset | Popup | `InspectorTransitionView.qml:53` |
|   | 20.6 | Preset name | Text field | `InspectorTransitionView.qml:90` |
|   | 20.7 | Export File... | Button | `InspectorTransitionView.qml:111` |
|   | 20.8 | Cancel | Button | `InspectorTransitionView.qml:118` |
|   | 20.9 | Save | Button | `InspectorTransitionView.qml:122` |
|   | 20.10 | Transition | Card | `InspectorTransitionView.qml:132` |
|   | 20.11 | Remove | Button | `InspectorTransitionView.qml:138` |
|   | 20.12 | Transition type | Drop-down | `InspectorTransitionView.qml:159` |
|   | 20.13 | Duration | Slider | `InspectorTransitionView.qml:172` |
|   | 20.14 | End at Cut / Center / Start at Cut | Choice bar | `InspectorTransitionView.qml:228` |
|   | 20.15 | Easing | Drop-down | `InspectorTransitionView.qml:253` |
|   | 20.16 | Look | Card | `InspectorTransitionView.qml:274` |
|   | 20.17 | Remove matte image | Icon button | `InspectorTransitionView.qml:324` |
|   | 20.18 | Choose Luma Matte... | Button | `InspectorTransitionView.qml:334` |
|   | 20.19 | Edge Softness | Slider | `InspectorTransitionView.qml:356` |
|   | 20.20 | Blur (name depends on the transition) | Slider | `InspectorTransitionView.qml:368` |
|   | 20.21 | Zoom (name depends on the transition) | Slider | `InspectorTransitionView.qml:380` |
|   | 20.22 | Direction / Angle | Slider | `InspectorTransitionView.qml:397` |
|   | 20.23 | Right / Down / Left / Up | Choice bar | `InspectorTransitionView.qml:408` |
|   | 20.24 | Invert (name depends on the transition) | Switch | `InspectorTransitionView.qml:426` |
|   | 20.25 | Tint color | Click or drag area | `InspectorTransitionView.qml:446` |
|   | 20.26 | Color Tint | Slider | `InspectorTransitionView.qml:457` |
|   | 20.27 | Presets | Card | `InspectorTransitionView.qml:470` |
|   | 20.28 | Save as Custom Preset... | Button | `InspectorTransitionView.qml:478` |
|   | 20.29 | Import .cptran... | Button | `InspectorTransitionView.qml:485` |

## 21. Keyframe curve editor

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 21.1 | Value / Speed | Choice bar | `KeyframeGraphPanel.qml:67` |
|   | 21.2 | Previous Keyframe | Icon button | `KeyframeGraphPanel.qml:77` |
|   | 21.3 | Add / Remove Keyframe at Playhead | Icon button | `KeyframeGraphPanel.qml:84` |
|   | 21.4 | Next Keyframe | Icon button | `KeyframeGraphPanel.qml:95` |
|   | 21.5 | Hold | Button | `KeyframeGraphPanel.qml:105` |
|   | 21.6 | Linear | Button | `KeyframeGraphPanel.qml:111` |
|   | 21.7 | Smooth | Button | `KeyframeGraphPanel.qml:117` |
|   | 21.8 | Aligned | Button | `KeyframeGraphPanel.qml:123` |
|   | 21.9 | Broken | Button | `KeyframeGraphPanel.qml:129` |
|   | 21.10 | Delete Selected Keyframes | Icon button | `KeyframeGraphPanel.qml:138` |
|   | 21.11 | Close Curve Editor | Icon button | `KeyframeGraphPanel.qml:146` |
|   | 21.12 | Property rows | Button | `KeyframeGraphPanel.qml:183` |
|   | 21.13 | Ease In | Button | `KeyframeGraphPanel.qml:200` |
|   | 21.14 | Ease Out | Button | `KeyframeGraphPanel.qml:205` |
|   | 21.15 | Ease I/O | Button | `KeyframeGraphPanel.qml:210` |
|   | 21.16 | 0.5x | Button | `KeyframeGraphPanel.qml:218` |
|   | 21.17 | 2x | Button | `KeyframeGraphPanel.qml:224` |
|   | 21.18 | Curve graph: drag keyframes and handles, box selection | Click or drag area | `KeyframeGraphPanel.qml:429` |

## 22. Video scopes

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 22.1 | 2x2 / Wave / Parade / Vec / Hist | Choice bar | `ScopesPanel.qml:104` |
|   | 22.2 | Close Scopes (Alt+S) | Icon button | `ScopesPanel.qml:117` |

## 23. Audio mixer

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 23.1 | CLIP Reset / Reset Peaks | Button | `AudioMixerPanel.qml:64` |
|   | 23.2 | Close Audio Mixer | Icon button | `AudioMixerPanel.qml:74` |
|   | 23.3 | Select a mixer strip | Click or drag area | `AudioMixerPanel.qml:130` |
|   | 23.4 | Strip mute (M) | Click or drag area | `AudioMixerPanel.qml:189` |
|   | 23.5 | Strip solo (S) | Click or drag area | `AudioMixerPanel.qml:218` |
|   | 23.6 | Strip pan | Slider | `AudioMixerPanel.qml:230` |
|   | 23.7 | Double-click pan to reset | Click or drag area | `AudioMixerPanel.qml:275` |
|   | 23.8 | Strip volume fader | Slider | `AudioMixerPanel.qml:294` |
|   | 23.9 | Double-click fader to reset | Click or drag area | `AudioMixerPanel.qml:350` |
|   | 23.10 | Voice and sound presets | Drop-down | `AudioMixerPanel.qml:485` |
|   | 23.11 | Reset | Button | `AudioMixerPanel.qml:499` |
|   | 23.12 | Equalizer on or off | Switch | `AudioMixerPanel.qml:530` |
|   | 23.13 | Equalizer band tabs (B1, B2, ...) | Click or drag area | `AudioMixerPanel.qml:568` |
|   | 23.14 | Equalizer curve, drag a band | Click or drag area | `AudioMixerPanel.qml:653` |
|   | 23.15 | Equalizer band on or off | Switch | `AudioMixerPanel.qml:708` |
|   | 23.16 | Band type | Drop-down | `AudioMixerPanel.qml:713` |
|   | 23.17 | Freq | Slider | `AudioMixerPanel.qml:723` |
|   | 23.18 | Gain | Slider | `AudioMixerPanel.qml:736` |
|   | 23.19 | Q (band width) | Slider | `AudioMixerPanel.qml:749` |
|   | 23.20 | Compressor on or off | Switch | `AudioMixerPanel.qml:791` |
|   | 23.21 | Thresh | Slider | `AudioMixerPanel.qml:820` |
|   | 23.22 | Ratio | Slider | `AudioMixerPanel.qml:827` |
|   | 23.23 | Attack | Slider | `AudioMixerPanel.qml:834` |
|   | 23.24 | Release | Slider | `AudioMixerPanel.qml:841` |
|   | 23.25 | Knee | Slider | `AudioMixerPanel.qml:848` |
|   | 23.26 | Makeup | Slider | `AudioMixerPanel.qml:855` |
|   | 23.27 | Limiter on or off | Switch | `AudioMixerPanel.qml:870` |
|   | 23.28 | Ceiling | Slider | `AudioMixerPanel.qml:884` |
|   | 23.29 | Noise reduction mode | Drop-down | `AudioMixerPanel.qml:933` |
|   | 23.30 | Strength | Slider | `AudioMixerPanel.qml:943` |
|   | 23.31 | Ducking on or off | Switch | `AudioMixerPanel.qml:998` |
|   | 23.32 | Ducking key track | Drop-down | `AudioMixerPanel.qml:1011` |
|   | 23.33 | Lower by | Slider | `AudioMixerPanel.qml:1024` |
|   | 23.34 | When above | Slider | `AudioMixerPanel.qml:1031` |
|   | 23.35 | Fade down | Slider | `AudioMixerPanel.qml:1038` |
|   | 23.36 | Fade back | Slider | `AudioMixerPanel.qml:1045` |

## 24. Export

### Export dialog

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 24.1 | Export | Popup | `ExportDialog.qml:9` |
|   | 24.2 | Save the export as | File window | `ExportDialog.qml:76` |
|   | 24.3 | Choose a folder for the queued exports | Folder window | `ExportDialog.qml:88` |
|   | 24.4 | One file / Several presets | Choice bar | `ExportDialog.qml:120` |
|   | 24.5 | Close | Icon button | `ExportDialog.qml:134` |
|   | 24.6 | Preset list | Click area | `ExportDialog.qml:224` |
|   | 24.7 | Reset | Button | `ExportDialog.qml:272` |
|   | 24.8 | Make it upright | Button | `ExportDialog.qml:299` |
|   | 24.9 | Only a part (seconds) | Switch | `ExportDialog.qml:321` |
|   | 24.10 | Part: start (seconds) | Text field | `ExportDialog.qml:327` |
|   | 24.11 | Part: end (seconds) | Text field | `ExportDialog.qml:335` |
|   | 24.12 | Output file | Text field | `ExportDialog.qml:352` |
|   | 24.13 | Browse | Button | `ExportDialog.qml:365` |
|   | 24.14 | Next free name | Button | `ExportDialog.qml:383` |
|   | 24.15 | 1080p + 9:16 + Sound | Button | `ExportDialog.qml:411` |
|   | 24.16 | Clear Selection | Button | `ExportDialog.qml:419` |
|   | 24.17 | Base name for several presets | Text field | `ExportDialog.qml:435` |
|   | 24.18 | Folder for several presets | Text field | `ExportDialog.qml:453` |
|   | 24.19 | Browse | Button | `ExportDialog.qml:465` |
|   | 24.20 | Adapt upright social presets to 9:16 | Switch | `ExportDialog.qml:473` |
|   | 24.21 | Only a part (seconds) | Switch | `ExportDialog.qml:484` |
|   | 24.22 | Part: start, several presets | Text field | `ExportDialog.qml:490` |
|   | 24.23 | Part: end, several presets | Text field | `ExportDialog.qml:498` |
|   | 24.24 | Find | Button | `ExportDialog.qml:576` |
|   | 24.25 | Keep Both | Button | `ExportDialog.qml:603` |
|   | 24.26 | Keep Both | Button | `ExportDialog.qml:613` |
|   | 24.27 | Replace | Button | `ExportDialog.qml:628` |
|   | 24.28 | Cancel | Button | `ExportDialog.qml:644` |
|   | 24.29 | Export Queue ( | Button | `ExportDialog.qml:721` |
|   | 24.30 | Cancel | Button | `ExportDialog.qml:728` |
|   | 24.31 | Add to Queue | Button | `ExportDialog.qml:737` |
|   | 24.32 | Export again / Export | Button | `ExportDialog.qml:749` |
|   | 24.33 | Add / to Queue / Add to Queue | Button | `ExportDialog.qml:767` |

### Export options

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 24.34 | Format | Drop-down | `ExportOptionsPanel.qml:60` |
|   | 24.35 | Codec | Drop-down | `ExportOptionsPanel.qml:66` |
|   | 24.36 | Resolution | Drop-down | `ExportOptionsPanel.qml:73` |
|   | 24.37 | Frames per second | Drop-down | `ExportOptionsPanel.qml:80` |
|   | 24.38 | Use | Button | `ExportOptionsPanel.qml:122` |
|   | 24.39 | Quality / Bitrate / File size | Choice bar | `ExportOptionsPanel.qml:150` |
|   | 24.40 | Quality | Slider | `ExportOptionsPanel.qml:159` |
|   | 24.41 | Bitrate or file size | Text field | `ExportOptionsPanel.qml:176` |
|   | 24.42 | Quick file sizes | Button | `ExportOptionsPanel.qml:199` |
|   | 24.43 | Include sound | Switch | `ExportOptionsPanel.qml:216` |
|   | 24.44 | Sound quality | Drop-down | `ExportOptionsPanel.qml:224` |

### After the export

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 24.45 | Share with an app... | Button | `ExportShareCard.qml:29` |
|   | 24.46 | Show in folder | Button | `ExportShareCard.qml:35` |
|   | 24.47 | Copy file | Button | `ExportShareCard.qml:40` |
|   | 24.48 | Open a platform website | Button | `ExportShareCard.qml:61` |

### Export Queue

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 24.49 | Export Queue | Popup | `ExportQueueDialog.qml:9` |
|   | 24.50 | Close | Icon button | `ExportQueueDialog.qml:69` |
|   | 24.51 | Dismiss | Button | `ExportQueueDialog.qml:100` |
|   | 24.52 | Continue | Button | `ExportQueueDialog.qml:129` |
|   | 24.53 | Retry Interrupted | Button | `ExportQueueDialog.qml:137` |
|   | 24.54 | Clear | Button | `ExportQueueDialog.qml:145` |
|   | 24.55 | Replace | Button | `ExportQueueDialog.qml:200` |
|   | 24.56 | Cancel | Button | `ExportQueueDialog.qml:210` |
|   | 24.57 | Show in folder | Button | `ExportQueueDialog.qml:343` |
|   | 24.58 | Retry | Button | `ExportQueueDialog.qml:351` |
|   | 24.59 | Cancel | Button | `ExportQueueDialog.qml:364` |
|   | 24.60 | Move up | Icon button | `ExportQueueDialog.qml:373` |
|   | 24.61 | Move down | Icon button | `ExportQueueDialog.qml:383` |
|   | 24.62 | Cancel waiting item | Icon button | `ExportQueueDialog.qml:393` |
|   | 24.63 | Remove from queue | Icon button | `ExportQueueDialog.qml:402` |
|   | 24.64 | When the queue is done | Drop-down | `ExportQueueDialog.qml:467` |
|   | 24.65 | Clear Finished | Button | `ExportQueueDialog.qml:489` |
|   | 24.66 | Retry Failed | Button | `ExportQueueDialog.qml:496` |
|   | 24.67 | Pause | Button | `ExportQueueDialog.qml:504` |
|   | 24.68 | Continue | Button | `ExportQueueDialog.qml:515` |

## 25. Convert, Upscale and timeline exchange

### Convert or Compress Files

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 25.1 | Convert or Compress Files | Popup | `ConvertDialog.qml:10` |
|   | 25.2 | Choose files to convert | File window | `ConvertDialog.qml:37` |
|   | 25.3 | Choose a folder for the new files | Folder window | `ConvertDialog.qml:44` |
|   | 25.4 | Close | Icon button | `ConvertDialog.qml:72` |
|   | 25.5 | Add files | Button | `ConvertDialog.qml:95` |
|   | 25.6 | Clear | Button | `ConvertDialog.qml:100` |
|   | 25.7 | Drop files here | Drop area | `ConvertDialog.qml:117` |
|   | 25.8 | Share | Icon button | `ConvertDialog.qml:188` |
|   | 25.9 | Show in folder | Icon button | `ConvertDialog.qml:194` |
|   | 25.10 | Remove from the list | Icon button | `ConvertDialog.qml:200` |
|   | 25.11 | Only change the format | Switch | `ConvertDialog.qml:238` |
|   | 25.12 | Next to each original | Icon button | `ConvertDialog.qml:264` |
|   | 25.13 | Choose | Button | `ConvertDialog.qml:270` |
|   | 25.14 | Stop | Button | `ConvertDialog.qml:302` |
|   | 25.15 | Convert / files | Button | `ConvertDialog.qml:310` |

### Upscale Video

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 25.16 | Upscale Video | Popup | `UpscaleDialog.qml:10` |
|   | 25.17 | Choose a Video to Upscale | File window | `UpscaleDialog.qml:32` |
|   | 25.18 | Choose Output Folder | Folder window | `UpscaleDialog.qml:40` |
|   | 25.19 | Close | Icon button | `UpscaleDialog.qml:61` |
|   | 25.20 | Source | Card | `UpscaleDialog.qml:71` |
|   | 25.21 | Choose File... | Button | `UpscaleDialog.qml:99` |
|   | 25.22 | Settings | Card | `UpscaleDialog.qml:109` |
|   | 25.23 | 2x / 4x | Choice bar | `UpscaleDialog.qml:123` |
|   | 25.24 | Standard (Fast GPU) / High (Real-ESRGAN) | Choice bar | `UpscaleDialog.qml:143` |
|   | 25.25 | Sharpness | Slider | `UpscaleDialog.qml:200` |
|   | 25.26 | Noise Control | Slider | `UpscaleDialog.qml:206` |
|   | 25.27 | Folder... | Button | `UpscaleDialog.qml:227` |
|   | 25.28 | Reset Output Folder | Icon button | `UpscaleDialog.qml:233` |
|   | 25.29 | Preview (2 s) | Button | `UpscaleDialog.qml:287` |
|   | 25.30 | Show Preview | Button | `UpscaleDialog.qml:295` |
|   | 25.31 | Resume / Pause | Button | `UpscaleDialog.qml:305` |
|   | 25.32 | Cancel | Button | `UpscaleDialog.qml:312` |
|   | 25.33 | Show in Folder | Button | `UpscaleDialog.qml:321` |
|   | 25.34 | Replace Clip | Button | `UpscaleDialog.qml:328` |
|   | 25.35 | Upscale Video | Button | `UpscaleDialog.qml:340` |

### Import Timeline

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 25.36 | Import Timeline | Popup | `ImportTimelineDialog.qml:11` |
|   | 25.37 | Choose Timeline File (.xml or .edl) | File window | `ImportTimelineDialog.qml:35` |
|   | 25.38 | Close | Icon button | `ImportTimelineDialog.qml:81` |
|   | 25.39 | Choose a Premiere Pro / DaVinci Resolve XML or CMX 3600 EDL file... | Text field | `ImportTimelineDialog.qml:102` |
|   | 25.40 | Browse | Button | `ImportTimelineDialog.qml:114` |
|   | 25.41 | EDL frame rate | Drop-down | `ImportTimelineDialog.qml:133` |
|   | 25.42 | EDL resolution | Drop-down | `ImportTimelineDialog.qml:156` |
|   | 25.43 | Find Missing Files... | Button | `ImportTimelineDialog.qml:200` |
|   | 25.44 | Cancel | Button | `ImportTimelineDialog.qml:316` |
|   | 25.45 | Done | Button | `ImportTimelineDialog.qml:325` |
|   | 25.46 | Import Again / Import Timeline | Button | `ImportTimelineDialog.qml:333` |

### Export Timeline

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 25.47 | Export Timeline | Popup | `ExportTimelineDialog.qml:11` |
|   | 25.48 | Save Timeline File | File window | `ExportTimelineDialog.qml:34` |
|   | 25.49 | Close | Icon button | `ExportTimelineDialog.qml:77` |
|   | 25.50 | Final Cut Pro 7 XML (.xml) / CMX 3600 EDL (.edl) | Choice bar | `ExportTimelineDialog.qml:93` |
|   | 25.51 | Drop-frame timecode (;) | Switch | `ExportTimelineDialog.qml:110` |
|   | 25.52 | Output file | Text field | `ExportTimelineDialog.qml:212` |
|   | 25.53 | Browse | Button | `ExportTimelineDialog.qml:223` |
|   | 25.54 | Replace | Button | `ExportTimelineDialog.qml:253` |
|   | 25.55 | Cancel | Button | `ExportTimelineDialog.qml:259` |
|   | 25.56 | Show in folder | Button | `ExportTimelineDialog.qml:282` |
|   | 25.57 | Cancel | Button | `ExportTimelineDialog.qml:290` |
|   | 25.58 | Export Timeline | Button | `ExportTimelineDialog.qml:299` |

## 26. Other dialogs

### Canvas & Aspect Ratio

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.1 | Canvas & Aspect Ratio | Popup | `SequenceSettingsDialog.qml:7` |
|   | 26.2 | Export Video Cover / Thumbnail Image | File window | `SequenceSettingsDialog.qml:38` |
|   | 26.3 | Done | Button | `SequenceSettingsDialog.qml:105` |
|   | 26.4 | Canvas presets | Click or drag area | `SequenceSettingsDialog.qml:201` |
|   | 26.5 | Custom width | Text field | `SequenceSettingsDialog.qml:227` |
|   | 26.6 | Custom height | Text field | `SequenceSettingsDialog.qml:242` |
|   | 26.7 | Apply | Button | `SequenceSettingsDialog.qml:250` |
|   | 26.8 | Fit / Fill | Choice bar | `SequenceSettingsDialog.qml:271` |
|   | 26.9 | Solid Color / Blur Backdrop | Choice bar | `SequenceSettingsDialog.qml:303` |
|   | 26.10 | Background color swatches | Click or drag area | `SequenceSettingsDialog.qml:342` |
|   | 26.11 | Background color code | Text field | `SequenceSettingsDialog.qml:355` |
|   | 26.12 | Blur Strength | Slider | `SequenceSettingsDialog.qml:371` |
|   | 26.13 | Backdrop Contrast Dim | Slider | `SequenceSettingsDialog.qml:384` |
|   | 26.14 | Set Cover at Playhead | Button | `SequenceSettingsDialog.qml:436` |
|   | 26.15 | Jump | Button | `SequenceSettingsDialog.qml:442` |
|   | 26.16 | Clear | Button | `SequenceSettingsDialog.qml:448` |
|   | 26.17 | Export Cover PNG/JPG | Button | `SequenceSettingsDialog.qml:456` |

### Multi-Camera Clip

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.18 | Multi-Camera Clip | Dialog | `MulticamDialog.qml:7` |
|   | 26.19 | Camera rows | Click or drag area | `MulticamDialog.qml:69` |
|   | 26.20 | Plays this sound / Use this sound | Button | `MulticamDialog.qml:123` |
|   | 26.21 | Include this camera | Switch | `MulticamDialog.qml:133` |
|   | 26.22 | By their sound / Same start / As on the timeline / By their sound / Same start | Choice bar | `MulticamDialog.qml:153` |
|   | 26.23 | Stop / Cancel | Button | `MulticamDialog.qml:198` |
|   | 26.24 | Working... / Create | Button | `MulticamDialog.qml:206` |

### Replace Clip

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.25 | Replace Clip | Dialog | `ReplaceClipDialog.qml:8` |
|   | 26.26 | Replace with a File | File window | `ReplaceClipDialog.qml:36` |
|   | 26.27 | Media list | Click or drag area | `ReplaceClipDialog.qml:132` |
|   | 26.28 | Start in the new file | Slider | `ReplaceClipDialog.qml:156` |
|   | 26.29 | Play slower instead | Switch | `ReplaceClipDialog.qml:213` |
|   | 26.30 | From File... | Button | `ReplaceClipDialog.qml:223` |
|   | 26.31 | Cancel | Button | `ReplaceClipDialog.qml:230` |
|   | 26.32 | Replace | Button | `ReplaceClipDialog.qml:235` |

### Paste Attributes

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.33 | Paste Attributes | Dialog | `PasteAttributesDialog.qml:6` |
|   | 26.34 | Attribute switches | Switch | `PasteAttributesDialog.qml:64` |
|   | 26.35 | Cancel | Button | `PasteAttributesDialog.qml:77` |
|   | 26.36 | Paste | Button | `PasteAttributesDialog.qml:82` |

### Keyboard Shortcuts

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.37 | Keyboard Shortcuts | Dialog | `ShortcutsDialog.qml:7` |
|   | 26.38 | Search actions or keys... | Text field | `ShortcutsDialog.qml:67` |
|   | 26.39 | Back to the original keys | Icon button | `ShortcutsDialog.qml:147` |
|   | 26.40 | Shortcut key (click to change) | Click or drag area | `ShortcutsDialog.qml:167` |
|   | 26.41 | Remove a key | Click or drag area | `ShortcutsDialog.qml:195` |
|   | 26.42 | Add a shortcut | Icon button | `ShortcutsDialog.qml:207` |
|   | 26.43 | Stop | Icon button | `ShortcutsDialog.qml:215` |
|   | 26.44 | Keep | Button | `ShortcutsDialog.qml:249` |
|   | 26.45 | Use Here | Button | `ShortcutsDialog.qml:254` |
|   | 26.46 | Reset All | Button | `ShortcutsDialog.qml:265` |
|   | 26.47 | Done | Button | `ShortcutsDialog.qml:273` |

### Find Missing Files

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.48 | Missing files | Dialog | `MissingFilesDialog.qml:10` |
|   | 26.49 | Choose the folder to search | Folder window | `MissingFilesDialog.qml:28` |
|   | 26.50 | Choose the file to use | File window | `MissingFilesDialog.qml:33` |
|   | 26.51 | Choose file | Button | `MissingFilesDialog.qml:86` |
|   | 26.52 | Stop | Button | `MissingFilesDialog.qml:109` |
|   | 26.53 | Search a folder | Button | `MissingFilesDialog.qml:114` |
|   | 26.54 | Close | Button | `MissingFilesDialog.qml:121` |

### Collect Project

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.55 | Collect project in one folder | Dialog | `CollectProjectDialog.qml:7` |
|   | 26.56 | Choose where the new folder goes | Folder window | `CollectProjectDialog.qml:20` |
|   | 26.57 | Only files that are on a timeline | Switch | `CollectProjectDialog.qml:35` |
|   | 26.58 | Stop | Button | `CollectProjectDialog.qml:75` |
|   | 26.59 | Show in folder | Button | `CollectProjectDialog.qml:81` |
|   | 26.60 | Close / Choose folder and copy | Button | `CollectProjectDialog.qml:87` |

### Memory and Caches

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.61 | Memory and Caches | Popup | `CacheDashboard.qml:8` |
|   | 26.62 | Close | Icon button | `CacheDashboard.qml:91` |
|   | 26.63 | Pause | Button | `CacheDashboard.qml:144` |
|   | 26.64 | Clearing... / Clear preview RAM | Button | `CacheDashboard.qml:149` |
|   | 26.65 | Done | Button | `CacheDashboard.qml:155` |

### About

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.66 | About CutPro | Dialog | `AboutDialog.qml:6` |
|   | 26.67 | Copied / Copy | Button | `AboutDialog.qml:68` |
|   | 26.68 | FFmpeg build information | Text box | `AboutDialog.qml:101` |
|   | 26.69 | Close | Button | `AboutDialog.qml:120` |

### Save, error and export prompts

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.70 | Save Changes? | Dialog | `Main.qml:753` |
|   | 26.71 | Cancel | Button | `Main.qml:777` |
|   | 26.72 | Don't Save | Button | `Main.qml:784` |
|   | 26.73 | Save | Button | `Main.qml:796` |
|   | 26.74 | Open or Save error | Dialog | `Main.qml:815` |
|   | 26.75 | OK | Button | `Main.qml:829` |
|   | 26.76 | Export in Progress | Dialog | `Main.qml:838` |
|   | 26.77 | Keep Exporting | Button | `Main.qml:851` |
|   | 26.78 | Stop Export and Close | Button | `Main.qml:858` |

### Open and Save As

| Done | ID | Control | Kind | Source |
| :-: | :-- | :-- | :-- | :-- |
|   | 26.79 | Open CutPro Project | File window | `Main.qml:125` |
|   | 26.80 | Save CutPro Project As | File window | `Main.qml:133` |

## 27. Keyboard shortcuts

| Done | ID | Action | Group | Default keys |
| :-: | :-- | :-- | :-- | :-- |
|   | 27.1 | Save project | Project | `Ctrl+S` |
|   | 27.2 | Save project as | Project | `Ctrl+Shift+S` |
|   | 27.3 | Open project | Project | `Ctrl+O` |
|   | 27.4 | Export | Project | `Ctrl+E` |
|   | 27.5 | Undo | Project | `Ctrl+Z` |
|   | 27.6 | Redo | Project | `Ctrl+Y, Ctrl+Shift+Z` |
|   | 27.7 | Play or pause | Playback | `Space` |
|   | 27.8 | One frame back | Playback | `Left` |
|   | 27.9 | One frame forward | Playback | `Right` |
|   | 27.10 | Go to the start | Playback | `Home` |
|   | 27.11 | Go to the end | Playback | `End` |
|   | 27.12 | Play backwards, press again for faster | Playback | `J` |
|   | 27.13 | Stop | Playback | `K` |
|   | 27.14 | Play, press again for faster | Playback | `L` |
|   | 27.15 | Render the slow parts | Playback | `Shift+Return` |
|   | 27.16 | Render the selected clips | Playback | none set |
|   | 27.17 | Show the selected file, or go back to the timeline | Source monitor | `Shift+O` |
|   | 27.18 | Mark in | Source monitor | `I` |
|   | 27.19 | Mark out | Source monitor | `O` |
|   | 27.20 | Go to the in mark | Source monitor | `Shift+I` |
|   | 27.21 | Go to the out mark | Source monitor | `Ctrl+Shift+O` |
|   | 27.22 | Clear the marks | Source monitor | `Ctrl+Shift+X` |
|   | 27.23 | Insert at the playhead | Source monitor | `,` |
|   | 27.24 | Overwrite at the playhead | Source monitor | `.` |
|   | 27.25 | Split at the playhead | Editing | `S, Ctrl+B` |
|   | 27.26 | Copy clips | Editing | `Ctrl+C` |
|   | 27.27 | Paste clips at the playhead | Editing | `Ctrl+V` |
|   | 27.28 | Duplicate clips | Editing | `Ctrl+D` |
|   | 27.29 | Copy attributes | Editing | `Ctrl+Alt+C` |
|   | 27.30 | Paste attributes | Editing | `Ctrl+Alt+V` |
|   | 27.31 | Replace clip | Editing | `Ctrl+R` |
|   | 27.32 | Delete | Editing | `Del` |
|   | 27.33 | Delete and close the gap | Editing | `Shift+Del` |
|   | 27.34 | Group clips | Editing | `Ctrl+G` |
|   | 27.35 | Ungroup clips | Editing | `Ctrl+Shift+G` |
|   | 27.36 | Nest clips into a sequence | Editing | `Ctrl+Shift+N` |
|   | 27.37 | Insert an adjustment layer | Editing | `Ctrl+Alt+A` |
|   | 27.38 | Freeze frame | Editing | none set |
|   | 27.39 | Snapping on or off | Editing | none set |
|   | 27.40 | Select | Tools | `V` |
|   | 27.41 | Ripple trim | Tools | `B` |
|   | 27.42 | Roll | Tools | `N` |
|   | 27.43 | Slip | Tools | `Y` |
|   | 27.44 | Slide | Tools | `U` |
|   | 27.45 | Add a marker at the playhead | Markers | `M` |
|   | 27.46 | Go to the next marker | Markers | `Shift+M` |
|   | 27.47 | Go to the previous marker | Markers | `Ctrl+Shift+M` |
|   | 27.48 | Zoom the timeline in | View | `=` |
|   | 27.49 | Zoom the timeline out | View | `-` |
|   | 27.50 | Keyframe curves | View | `Shift+K` |
|   | 27.51 | Video scopes | View | `Alt+S` |
|   | 27.52 | Audio mixer | View | `Alt+M` |
|   | 27.53 | Camera view | View | `Alt+C` |
|   | 27.54 | Pop out or dock preview | View | `Alt+P` |
|   | 27.55 | Cut to camera 1 to 9 | Multi-camera, 9 actions | `1` to `9` |
|   | 27.56 | Change this piece to camera 1 to 9 | Multi-camera, 9 actions | `Ctrl+1` to `Ctrl+9` |
