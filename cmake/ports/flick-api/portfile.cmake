# header-only library
vcpkg_from_github(
    OUT_SOURCE_PATH FLICK_PATH
    REPO Fuzzlesz/FUCK_API
    REF 0e11e88c4c3ae2f013a1235356b3c3f57e896d4a
    SHA512 8040b134c5e12994b6d34cdcd0b75d5f662fb7fcda6f751b55650e962a62f39b7e2ee460829966009cfffcace8e84a246c98e5cf2e0b8f8de889a99c21ed7ef4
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
# Keep v7 as the minimum host connection floor while callers gate v8+ and v9+ slots on iface->version
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/FUCK_API.h" "if (!iface || iface->version < FUCK_API_VERSION) {\n\t\t\tSKSE::log::error(\"FUCK API Version Mismatch: Expected {}, found {}\", FUCK_API_VERSION, iface ? iface->version : 0);" "if (!iface || iface->version < 7) {\n\t\t\tSKSE::log::error(\"FUCK API Version Mismatch: Expected >= 7, found {}\", iface ? iface->version : 0);")
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/imconfig.h" "//#define IMGUI_USE_WCHAR32" "#define IMGUI_USE_WCHAR32")
vcpkg_install_copyright(FILE_LIST "${FLICK_PATH}/LICENSE.md" "${FLICK_PATH}/LICENSE-gameicons.md" "${IMGUI_PATH}/LICENSE.txt")
