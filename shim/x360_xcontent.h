// Forced into the game units that list and mount content packages (unit-flags.txt): these names become the overlay's
// (src/x360_dlc.cpp), which adds the expansion maps the installer imported (game:\dlc\<pack>) to the marketplace
// listing and mounts them; every other package and enumeration goes to the system's own calls. Included first, so
// the XDK's own declarations become the declarations of these functions: the signatures cannot drift.
#ifndef X360_XCONTENT_H
#define X360_XCONTENT_H

#define XContentCreateEnumerator x360_XContentCreateEnumerator
#define XEnumerate x360_XEnumerate
#define XContentCreateEx x360_XContentCreateEx
#define XContentClose x360_XContentClose

#endif
