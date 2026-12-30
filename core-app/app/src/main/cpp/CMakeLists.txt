cmake_minimum_required(VERSION 3.22.1)
project(iosmaps_core LANGUAGES C CXX)
# libiosmapscore.so — the whole native side of "iOS Maps Core" (2026-12-10): HTTPS (libcurl on BoringSSL), Apple manifest/tile
# auth (engine/), VMP4 decode, Vulkan drawing, log upload. Libraries are pinned tarballs (FetchContent), nothing hand-rolled:
#  - BoringSSL: same pinned commit as renderer-core (built static, hidden symbols; Android apps must not use platform libcrypto).
#  - curl 8.24.0 (MIT): HTTP client, OpenSSL backend on BoringSSL (curl's CMake supports BoringSSL; detection preset below).
#  - volk (vendored, MIT): Vulkan loader. glslc (NDK) compiles the shaders offline.
# Always optimised, including Debug (the old app measured -O0 tile decode ~7x slower); -g keeps crash symbols.
set(CMAKE_C_FLAGS_DEBUG "-O2 -g")
set(CMAKE_CXX_FLAGS_DEBUG "-O2 -g")
include(FetchContent)

# --- BoringSSL -------------------------------------------------------------------------------------------------------
set(IOSMAPS_BORINGSSL_COMMIT e03ce00244c9e38f60a52245d3c8a4e4669780ea)   # google/boringssl main, 2026-12-10
FetchContent_Declare(iosmaps_boringssl
    URL "https://github.com/google/boringssl/archive/${IOSMAPS_BORINGSSL_COMMIT}.tar.gz"
    URL_HASH SHA256=0fd24e1e93f199c443718d964881a43380dd6b628a49078b1af22dcddd01d8cd)
# --- nlohmann/json 3.12.0 (MIT, header-only): the decoded protobuf tree + compact route JSON of apple_directions.cpp ---------
FetchContent_Declare(iosmaps_json
    URL "https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz"
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
# --- curl ------------------------------------------------------------------------------------------------------------
FetchContent_Declare(iosmaps_curl
    URL "https://curl.se/download/curl-8.24.0.tar.gz"
    URL_HASH SHA256=879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4)

set(BUILD_TESTING OFF CACHE BOOL "library tests are not built in the app" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "dependencies are static" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

FetchContent_GetProperties(iosmaps_boringssl)
if(NOT iosmaps_boringssl_POPULATED)
  FetchContent_Populate(iosmaps_boringssl)
  add_subdirectory("${iosmaps_boringssl_SOURCE_DIR}" "${iosmaps_boringssl_BINARY_DIR}" EXCLUDE_FROM_ALL)
endif()
set(IOSMAPS_BORINGSSL_INCLUDE "${iosmaps_boringssl_SOURCE_DIR}/include")

FetchContent_GetProperties(iosmaps_json)
if(NOT iosmaps_json_POPULATED)
  FetchContent_Populate(iosmaps_json)   # header only: include dir below, no add_subdirectory
endif()

FetchContent_GetProperties(iosmaps_curl)
if(NOT iosmaps_curl_POPULATED)
  FetchContent_Populate(iosmaps_curl)
  # curl calls find_package(OpenSSL); cmake/FindOpenSSL.cmake answers with the in-tree BoringSSL targets. curl prepends its own
  # CMake/ dir to the module path, which has no FindOpenSSL.cmake, so this one is found before CMake's built-in module.
  list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
  # curl's TLS-library probes link test programs against OpenSSL::*; try_compile cannot link a target built in this tree, so
  # the answers for this BoringSSL commit are given (each is `if(NOT DEFINED ...)` in curl-8.24.0/CMakeLists.txt):
  set(HAVE_AWSLC 0 CACHE INTERNAL "")
  set(HAVE_BORINGSSL 1 CACHE INTERNAL "")            # include/openssl/base.h defines OPENSSL_IS_BORINGSSL
  set(HAVE_LIBRESSL 0 CACHE INTERNAL "")
  set(HAVE_DES_ECB_ENCRYPT 1 CACHE INTERNAL "")      # include/openssl/des.h:63
  set(HAVE_SSL_SET0_WBIO 1 CACHE INTERNAL "")        # include/openssl/ssl.h
  foreach(option CURL_USE_OPENSSL CURL_ENABLE_SSL CURL_DISABLE_INSTALL CURL_DISABLE_LDAP CURL_DISABLE_LDAPS)
    set(${option} ON CACHE BOOL "" FORCE)
  endforeach()
  # curl's lib/CMakeLists.txt:342 calls export(TARGETS libcurl_static ...) whenever CURL_ENABLE_EXPORT_TARGET is ON (its
  # default); CURL_DISABLE_INSTALL does not cover it. A static library's link dependencies must then be exported too, and
  # the in-tree BoringSSL ssl/crypto targets are not (CI run 48573477338: "requires target ssl that is not in any export
  # set"). curl added this option for exactly this embedding case (curl PR #7060). We use curl in-tree only.
  set(CURL_ENABLE_EXPORT_TARGET OFF CACHE BOOL "" FORCE)
  foreach(option BUILD_CURL_EXE BUILD_STATIC_CURL BUILD_LIBCURL_DOCS ENABLE_CURL_MANUAL BUILD_EXAMPLES PICKY_COMPILER
                 CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_USE_LIBSSH CURL_USE_GSSAPI USE_LIBIDN2 USE_NGHTTP2 USE_NGTCP2
                 USE_QUICHE ENABLE_ARES CURL_CA_FALLBACK CURL_LTO)
    set(${option} OFF CACHE BOOL "" FORCE)
  endforeach()
  set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
  # Tile cancellation uses the multi poll loop; a synchronous resolver would block its demand checks.
  set(ENABLE_THREADED_RESOLVER ON CACHE BOOL "nonblocking DNS for cancellable tile transfers" FORCE)
  # zlib ON: Apple's edge sometimes sends tiles gzip-encoded even when not asked (CI run 48589646118, z12 tile, US runner);
  # curl decodes gzip/deflate only when built with zlib (CURLOPT_ACCEPT_ENCODING man page). NDK sysroot provides zlib.
  set(CURL_ZLIB ON CACHE STRING "" FORCE)
  foreach(option CURL_BROTLI CURL_ZSTD)
    set(${option} OFF CACHE STRING "" FORCE)
  endforeach()
  set(CURL_CA_BUNDLE "none" CACHE STRING "" FORCE)     # CA certificates come from the app asset (CURLOPT_CAINFO_BLOB)
  set(CURL_CA_PATH "none" CACHE STRING "" FORCE)
  add_subdirectory("${iosmaps_curl_SOURCE_DIR}" "${iosmaps_curl_BINARY_DIR}" EXCLUDE_FROM_ALL)
endif()

# Back to defaults for our own library (JNI symbols must stay visible).
unset(CMAKE_C_VISIBILITY_PRESET)
unset(CMAKE_CXX_VISIBILITY_PRESET)
unset(CMAKE_VISIBILITY_INLINES_HIDDEN)

# --- shaders (offline SPIR-V, embedded as C words) -------------------------------------------------------------------
find_program(IOSMAPS_GLSLC NAMES glslc HINTS "${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64" REQUIRED)
set(IOSMAPS_SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/shaders")
foreach(program map label solid globe_base sky_atmo sky_stars ground landmark sat flyover_mesh flyover_splat marks glass)
 foreach(stage vert frag)
  set(output "${IOSMAPS_SHADER_OUT}/${program}.${stage}.inc")
  add_custom_command(OUTPUT "${output}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
      COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${program}.${stage}" -o "${output}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${program}.${stage}"
      VERBATIM)
  list(APPEND IOSMAPS_SHADERS "${output}")
 endforeach()
endforeach()
# Instanced tree variant of the landmark vertex stage (terrain-on step 5; shares landmark.frag).
set(output "${IOSMAPS_SHADER_OUT}/landmark_inst.vert.inc")
add_custom_command(OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
    COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/landmark_inst.vert" -o "${output}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/landmark_inst.vert"
    VERBATIM)
list(APPEND IOSMAPS_SHADERS "${output}")
# Globe variant of the map vertex stage (bends tiles onto the WGS84 globe; shares map.frag).
set(output "${IOSMAPS_SHADER_OUT}/map_globe.vert.inc")
add_custom_command(OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
    COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/map_globe.vert" -o "${output}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/map_globe.vert"
    VERBATIM)
list(APPEND IOSMAPS_SHADERS "${output}")
# Shaded ground of the hiking map: the same map shaders with SHADE set.
foreach(shader map.vert map_globe.vert map.frag)
  set(output "${IOSMAPS_SHADER_OUT}/shade_${shader}.inc")
  add_custom_command(OUTPUT "${output}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
      COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -DSHADE -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${output}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}"
      VERBATIM)
  list(APPEND IOSMAPS_SHADERS "${output}")
endforeach()
# Perspective (tilted / rotated) variant of the building vertex stage (shares solid.frag), items 11-13.
set(output "${IOSMAPS_SHADER_OUT}/solid_globe.vert.inc")
add_custom_command(OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
    COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/solid_globe.vert" -o "${output}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/solid_globe.vert"
    VERBATIM)
list(APPEND IOSMAPS_SHADERS "${output}")
# Style-79 polar cap ground vertex stage (ECEF boxes, shares ground.frag), item 5c.
set(output "${IOSMAPS_SHADER_OUT}/ground_ecef.vert.inc")
add_custom_command(OUTPUT "${output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${IOSMAPS_SHADER_OUT}"
    COMMAND "${IOSMAPS_GLSLC}" --target-env=vulkan1.1 -Werror -O -mfmt=c "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ground_ecef.vert" -o "${output}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ground_ecef.vert"
    VERBATIM)
list(APPEND IOSMAPS_SHADERS "${output}")
add_custom_target(iosmaps_core_shaders DEPENDS ${IOSMAPS_SHADERS})
# Apple directions protobuf schema (tools/directions_schema.py), embedded as bytes for apple_directions_schema.cpp.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/directions_schema.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/directions_schema.json" IOSMAPS_DIRSCHEMA_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," IOSMAPS_DIRSCHEMA_BYTES "${IOSMAPS_DIRSCHEMA_HEX}")
file(WRITE "${IOSMAPS_SHADER_OUT}/directions_schema.json.inc" "${IOSMAPS_DIRSCHEMA_BYTES}")
# Star catalogue for the globe sky (S2): VectorKit 24B156's embedded sky/stars.bin (10000 x 3 float32, extracted
# 2026-12-17, sha256 ccbd07a8...), embedded as C bytes for globe::starVertices (vk_renderer.cpp kSkyStars).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/sky_stars.bin")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/sky_stars.bin" IOSMAPS_STARS_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," IOSMAPS_STARS_BYTES "${IOSMAPS_STARS_HEX}")
file(WRITE "${IOSMAPS_SHADER_OUT}/sky_stars.bin.inc" "${IOSMAPS_STARS_BYTES}")
# Globe ground ambient cube (item 5b): VectorKit 24B156 sky20Grey0..5 PNG faces (+X,-X,+Y,-Y,+Z,-Z, 8 x 8 RGBA8 source bytes,
# extracted by Codex 2026-12-17 from the resource manifest), converted to linear by VkGround at init.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/sky20grey.rgba")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/sky20grey.rgba" IOSMAPS_SKYGREY_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," IOSMAPS_SKYGREY_BYTES "${IOSMAPS_SKYGREY_HEX}")
file(WRITE "${IOSMAPS_SHADER_OUT}/sky20grey.rgba.inc" "${IOSMAPS_SKYGREY_BYTES}")

# --- the app library --------------------------------------------------------------------------------------------------
# Reuse the retained Apple-specific decoders and pinned MIT meshoptimizer 1.3 indexing only; no Java wire, no new decoder.
# Invocation: app build on Actions. Contract: geometry compaction happens once on local workers; no runtime dependency fetch.
# Verification: detail_check uses these same sources before the Android build.
set(IOSMAPS_RENDERER "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../renderer-core")
add_library(iosmapscore SHARED
    core_jni.cpp core.cpp screen_ticks.cpp camera.cpp globe.cpp diag.cpp net.cpp vmp4.cpp elevation_raster.cpp scene.cpp mesh.cpp solid_mesh.cpp vk_renderer.cpp vertex_pool.cpp apple_tiles.cpp style.cpp text_engine.cpp label_gpu.cpp ground.cpp ground_gpu.cpp landmark.cpp landmark_gpu.cpp satellite.cpp sat_gpu.cpp sat_heights.cpp flyover.cpp flyover_gpu.cpp marks_gpu.cpp glass_gpu.cpp
    apple_directions.cpp apple_directions_net.cpp apple_planner.cpp apple_directions_schema.cpp nav_engine.cpp nav_matcher.cpp nav_session.cpp nav_camera.cpp road_decal.cpp route_drape.cpp traffic.cpp transit.cpp puck.cpp house_numbers.cpp indoor.cpp hiking.cpp
    third_party/libtess2/Source/bucketalloc.c third_party/libtess2/Source/dict.c third_party/libtess2/Source/geom.c
    third_party/libtess2/Source/mesh.c third_party/libtess2/Source/priorityq.c third_party/libtess2/Source/sweep.c third_party/libtess2/Source/tess.c
    third_party/volk/volk.c third_party/meshoptimizer/indexgenerator.cpp third_party/meshoptimizer/allocator.cpp
    "${IOSMAPS_RENDERER}/dv3d.cpp" "${IOSMAPS_RENDERER}/tmesh.cpp" "${IOSMAPS_RENDERER}/bldg142.cpp" "${IOSMAPS_RENDERER}/dvas.cpp")
add_dependencies(iosmapscore iosmaps_core_shaders)
# Nav follow camera maths in Rust (core-app/navcam): cargo builds one static library per ABI.
set(IOSMAPS_NAVCAM "${CMAKE_CURRENT_SOURCE_DIR}/../../../../navcam")
if(ANDROID_ABI STREQUAL "arm64-v8a")
  set(IOSMAPS_RUST_TARGET aarch64-linux-android)
elseif(ANDROID_ABI STREQUAL "x86_64")
  set(IOSMAPS_RUST_TARGET x86_64-linux-android)
else()
  message(FATAL_ERROR "navcam: no Rust target for ${ANDROID_ABI}")
endif()
find_program(IOSMAPS_CARGO cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin" REQUIRED)
set(IOSMAPS_NAVCAM_LIB "${CMAKE_CURRENT_BINARY_DIR}/navcam/${IOSMAPS_RUST_TARGET}/release/libnavcam.a")
add_custom_command(OUTPUT "${IOSMAPS_NAVCAM_LIB}"
    COMMAND "${CMAKE_COMMAND}" -E env "CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/navcam"
            "${IOSMAPS_CARGO}" build --release --locked --target ${IOSMAPS_RUST_TARGET} --manifest-path "${IOSMAPS_NAVCAM}/Cargo.toml"
    DEPENDS "${IOSMAPS_NAVCAM}/Cargo.toml" "${IOSMAPS_NAVCAM}/Cargo.lock" "${IOSMAPS_NAVCAM}/src/lib.rs" "${IOSMAPS_NAVCAM}/src/table.rs" "${IOSMAPS_NAVCAM}/src/drape.rs" "${IOSMAPS_NAVCAM}/src/traffic.rs"
            "${IOSMAPS_NAVCAM}/src/traffic_join.rs" "${IOSMAPS_NAVCAM}/src/puck.rs" "${IOSMAPS_NAVCAM}/src/route_match.rs" "${IOSMAPS_NAVCAM}/src/alerts.rs" "${IOSMAPS_NAVCAM}/src/sun.rs" "${IOSMAPS_NAVCAM}/src/heights.rs" "${IOSMAPS_NAVCAM}/src/transit.rs" "${IOSMAPS_NAVCAM}/src/transit_layout.rs" "${IOSMAPS_NAVCAM}/src/venues.rs" "${IOSMAPS_NAVCAM}/src/contours.rs" "${IOSMAPS_NAVCAM}/src/packed.rs" "${IOSMAPS_NAVCAM}/src/regions.rs" "${IOSMAPS_NAVCAM}/src/small_issues.rs" "${IOSMAPS_NAVCAM}/src/name_timer.rs" "${IOSMAPS_NAVCAM}/src/route_traffic.rs" "${IOSMAPS_NAVCAM}/src/offline.rs" "${IOSMAPS_NAVCAM}/src/offline_search.rs" "${IOSMAPS_NAVCAM}/src/model_view.rs" "${IOSMAPS_NAVCAM}/src/view_cells.rs" "${IOSMAPS_NAVCAM}/src/route_arrows.rs"
    VERBATIM)
add_custom_target(iosmaps_navcam DEPENDS "${IOSMAPS_NAVCAM_LIB}")
add_dependencies(iosmapscore iosmaps_navcam)
target_compile_features(iosmapscore PRIVATE cxx_std_17)
target_compile_options(iosmapscore PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -ffp-contract=off>)
target_compile_definitions(iosmapscore PRIVATE VK_NO_PROTOTYPES VK_USE_PLATFORM_ANDROID_KHR)
target_include_directories(iosmapscore PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libtess2/Include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/volk" "${IOSMAPS_SHADER_OUT}" "${iosmaps_curl_SOURCE_DIR}/include"
    "${iosmaps_json_SOURCE_DIR}/single_include")
target_link_libraries(iosmapscore PRIVATE "${IOSMAPS_NAVCAM_LIB}" CURL::libcurl_static ssl crypto z android jnigraphics log dl)
