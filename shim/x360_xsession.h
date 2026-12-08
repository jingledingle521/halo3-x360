// Forced into the game units that make Live session calls (unit-flags.txt): every XSession* name below becomes the
// overlay's (src/x360_live_sessions.cpp), which keeps a session on SlopBox Live for a player signed in to it and hands
// everything else to the system's own calls. Included first, so the XDK's own declarations become the declarations
// of these functions: the signatures cannot drift.
#ifndef X360_XSESSION_H
#define X360_XSESSION_H

#define XSessionCreate x360_XSessionCreate
#define XSessionDelete x360_XSessionDelete
#define XSessionStart x360_XSessionStart
#define XSessionEnd x360_XSessionEnd
#define XSessionModify x360_XSessionModify
#define XSessionJoinRemote x360_XSessionJoinRemote
#define XSessionLeaveRemote x360_XSessionLeaveRemote
#define XSessionMigrateHost x360_XSessionMigrateHost
#define XSessionGetDetails x360_XSessionGetDetails
#define XSessionArbitrationRegister x360_XSessionArbitrationRegister
#define XSessionWriteStats x360_XSessionWriteStats
#define XSessionSearchByID x360_XSessionSearchByID
#define XSessionSearchEx x360_XSessionSearchEx

#endif
