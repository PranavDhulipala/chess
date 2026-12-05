# Track 3 labs: programs that are *supposed* to misbehave. Built only with
#   -DCHESSCPP_BUILD_LABS=ON
# and never registered as tests. Instructions: docs/labs/track03.md.

# --- ODR violation ---------------------------------------------------------
# Two .cpp files define the same inline function differently. It compiles,
# it links (no diagnostic required!), and what it prints depends on the
# build type and the link order.
add_executable(lab_odr odr/main.cpp odr/rules_a.cpp odr/rules_b.cpp)
target_link_libraries(lab_odr PRIVATE chess_warnings)

# The same program with the two files linked the other way round.
add_executable(lab_odr_swapped odr/main.cpp odr/rules_b.cpp odr/rules_a.cpp)
target_link_libraries(lab_odr_swapped PRIVATE chess_warnings)

# --- ABI break ---------------------------------------------------------------
# lab_abi_v2 is "version 2" of a shared library: a struct in its public
# header gained a member. lab_abi_app was compiled against the version 1
# header (ABI_V2 not defined) but runs with the version 2 library. The pimpl
# class in the same header survives the change; the plain struct does not.
add_library(lab_abi_v2 SHARED abi/options.cpp)
target_include_directories(lab_abi_v2 PUBLIC abi)
target_compile_definitions(lab_abi_v2 PRIVATE ABI_V2 LAB_ABI_BUILDING)
target_link_libraries(lab_abi_v2 PRIVATE chess_warnings)
set_target_properties(lab_abi_v2 PROPERTIES CXX_VISIBILITY_PRESET hidden)

add_executable(lab_abi_app abi/app.cpp)
target_link_libraries(lab_abi_app PRIVATE lab_abi_v2 chess_warnings)

# Windows: the DLL must be next to the .exe.
set_target_properties(lab_abi_v2 lab_abi_app PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
