# cmake -DHDD=<folder> -P make-hdd.cmake
#
# xbeloader's virtual Xbox hard disk (RECOMP_XBOX_ROOT), laid out the way
# Theseus and xbeloader expect it:
#   C/ (Partition2)  E/ (Partition1: UDATA, TDATA, TitleCache)  F/  G/
#   Games/           one folder per game (Name/default.xbe, Name/game/default.xbe, Name.iso)
#   System/          Cache, SystemData, TitleData, UserData, xbeloader.env
# Only empty folders and the default settings file. The cache partitions
# (System/Partition*.img) are made by the runtime when a title first uses
# them. No dashboard or game files are ever put here.
if(NOT HDD)
    message(FATAL_ERROR "make-hdd.cmake: pass -DHDD=<folder>")
endif()
foreach(d C E/UDATA E/TDATA E/TitleCache F G Games
          System/Cache System/SystemData System/TitleData System/UserData)
    file(MAKE_DIRECTORY "${HDD}/${d}")
endforeach()
# Theseus's Xbox settings page rewrites this file; these are its defaults.
if(NOT EXISTS "${HDD}/System/xbeloader.env")
    file(WRITE "${HDD}/System/xbeloader.env"
"# Written by the dashboard's Xbox settings page; edits here are replaced.
# A game's own xbeloader.env wins over this file.
RECOMP_VK_SCALE=4
RECOMP_VULKAN=1
RECOMP_FXAA=0
RECOMP_TEX_ANISO=0
RECOMP_VIDEO_WIDESCREEN=1
RECOMP_VIDEO_480P=0
RECOMP_FULLSCREEN=0
RECOMP_WINDOW_SCALE=2
RECOMP_PRESENT_VSYNC=1
RECOMP_KEYBOARD=1
RECOMP_MOUSE_SENS=1.00
RECOMP_RUMBLE=1
RECOMP_LANGUAGE=1
RECOMP_NET=1
RECOMP_GUEST_CPUS=one
RECOMP_GUEST_PRIO=1
RECOMP_TSC=xbox
")
endif()
message(STATUS "Xbox HDD folder: ${HDD}")
