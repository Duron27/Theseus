# cmake -DDIST=<theseus folder> -DHDD=<hdd folder> -P theseus-hdd-config.cmake
#
# Points a Theseus install at an Xbox HDD folder that is not the install folder
# (Theseus's default root is its own folder, Games beneath it). It makes the
# install portable (portable.txt: settings in UserData beside it) and gives it
# a desktop.ini with XboxRootDir set: the shipped one plus that key. An
# existing UserData/Configs/desktop.ini is left alone.
set(ini "${DIST}/UserData/Configs/desktop.ini")
file(TOUCH "${DIST}/portable.txt")
if(EXISTS "${ini}")
    message(STATUS "Theseus settings already in ${ini}; XboxRootDir not changed")
    return()
endif()
file(READ "${DIST}/Configs/desktop.ini" shipped)
string(REPLACE "[Desktop]\n" "[Desktop]\nXboxRootDir=${HDD}\n" out "${shipped}")
file(MAKE_DIRECTORY "${DIST}/UserData/Configs")
file(WRITE "${ini}" "${out}")
message(STATUS "Theseus: Xbox root ${HDD} (${ini})")
