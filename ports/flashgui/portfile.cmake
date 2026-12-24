vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

# REF / SHA512 need a pushed tag or commit of get2work/flashgui, see docs/build.md
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO get2work/flashgui
    REF <commit-sha-or-tag>
    SHA512 <sha512-of-source-archive>
    HEAD_REF master
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DFLASHGUI_BUILD_EXAMPLES=OFF
        -DFLASHGUI_INSTALL_FLAT_ARCHIVES=ON
)

vcpkg_cmake_install()

vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/flashgui)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
