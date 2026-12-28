cmake_minimum_required(VERSION 3.21)
project(kizkey-fcitx5 LANGUAGES CXX)

find_package(Fcitx5Core REQUIRED)
include(GNUInstallDirs)
find_package(Python3 REQUIRED COMPONENTS Interpreter Development.Embed)
set(PYBIND11_FINDPYTHON ON)
find_package(pybind11 CONFIG REQUIRED)

add_library(kizkey MODULE kizkey.cpp)
target_compile_features(kizkey PRIVATE cxx_std_20)
target_link_libraries(kizkey PRIVATE Fcitx5::Core pybind11::headers Python3::Python)
target_compile_definitions(kizkey PRIVATE
  KIZKEY_PYTHON="${Python3_EXECUTABLE}"
  KIZKEY_CLI="${CMAKE_INSTALL_FULL_BINDIR}/contextime"
  KIZKEY_PROFILES="${CMAKE_INSTALL_FULL_DATADIR}/kizkey/profiles.json"
)
set_target_properties(kizkey PROPERTIES PREFIX "")

install(TARGETS kizkey LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/fcitx5")
install(FILES kizkey.conf DESTINATION "${CMAKE_INSTALL_DATADIR}/fcitx5/addon")
install(PROGRAMS ../contextime.py DESTINATION "${CMAKE_INSTALL_BINDIR}" RENAME contextime)
install(FILES ../examples/profiles.json DESTINATION "${CMAKE_INSTALL_DATADIR}/kizkey")

include(CTest)
if(BUILD_TESTING)
  add_executable(test_kizkey test_kizkey.cpp)
  target_compile_features(test_kizkey PRIVATE cxx_std_20)
  target_link_libraries(test_kizkey PRIVATE Fcitx5::Core)
  add_test(NAME kizkey-fcitx5 COMMAND test_kizkey --disable=all --enable=kizkey)
endif()
