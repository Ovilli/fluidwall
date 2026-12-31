# The Plasma 6 wallpaper. Build after installing fluidwall itself, whose picture it uses:
#   cmake -B build-kde -S kde -DCMAKE_INSTALL_PREFIX=/usr && cmake --build build-kde && sudo cmake --install build-kde
cmake_minimum_required(VERSION 3.22)
project(fluidwall-plasma C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)
set(BUILD_SHARED_LIBS ON)   # Plasma loads the plugin at run time
add_compile_definitions(QT_NO_KEYWORDS)   # GLib uses "signals" as a name
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs6)
include(ECMQmlModule)
find_package(Qt6 6.6 REQUIRED COMPONENTS Quick OpenGL)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET epoxy gdk-pixbuf-2.0 gio-2.0)

ecm_add_qml_module(fluidwallplugin URI io.github.ovilli.fluidwall VERSION 1.0 GENERATE_PLUGIN_SOURCE)
target_sources(fluidwallplugin PRIVATE fluiditem.cpp fluiditem.h ../src/engine.c ../src/image.c ../src/config.c)
target_compile_definitions(fluidwallplugin PRIVATE DATADIR="${CMAKE_INSTALL_PREFIX}/share/fluidwall")
target_link_libraries(fluidwallplugin PRIVATE Qt6::Quick Qt6::OpenGL PkgConfig::DEPS m)
ecm_finalize_qml_module(fluidwallplugin DESTINATION ${KDE_INSTALL_QMLDIR})
install(DIRECTORY package/ DESTINATION ${KDE_INSTALL_DATADIR}/plasma/wallpapers/io.github.ovilli.fluidwall)
