# header-only library
vcpkg_from_github(
    OUT_SOURCE_PATH FLICK_PATH
    REPO Fuzzlesz/FUCK_API
    REF bc23f743d269f7c3c1f562aa49af986200a5406e
    SHA512 0c42c576cbcec50fceb3eced61645daa2a729b50288d0a5c907cab120dcd89a7effca6c1e31c79bf91e8b8e3509c040f194c8d9a9d5b984fd5a5def86f1f92e1
    HEAD_REF main
)
vcpkg_from_github(
    OUT_SOURCE_PATH IMGUI_PATH
    REPO powerof3/imgui
    REF fbbe3efd107e960f864d2944fdf280b465110bad
    SHA512 33909f0161af0052158adc5a3469df750718b65bbedc6df20f50b568a1c9a22c4f71a1f3de215bc0002c4389c6e7598009eca63ba77c1aef2d564ab5a5560d5c
    HEAD_REF features/precisetextshadows
)

# Install codes
file(INSTALL "${FLICK_PATH}/FUCK_API.h" "${FLICK_PATH}/IconsGameIcons.h" "${FLICK_PATH}/IconsFontAwesome6.h" "${IMGUI_PATH}/imgui.h" "${IMGUI_PATH}/imconfig.h" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/imconfig.h" "//#define IMGUI_USE_WCHAR32" "#define IMGUI_USE_WCHAR32")
vcpkg_install_copyright(FILE_LIST "${FLICK_PATH}/LICENSE.md" "${FLICK_PATH}/LICENSE-gameicons.md" "${IMGUI_PATH}/LICENSE.txt")
