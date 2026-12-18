cmake_minimum_required(VERSION 3.16)
project(lin-utils C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)

# Host side of the lin_usb protocol, the LDF reader and writer, shared by all tools
add_library(lin_usb_host STATIC lin_usb_host.c ldf_parser.c ldf_writer.c)
target_include_directories(lin_usb_host PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/../../include/lin_usb)
target_link_libraries(lin_usb_host PUBLIC PkgConfig::LIBUSB)
target_compile_options(lin_usb_host PRIVATE -Wall -Wextra)

foreach(tool lindump linsend linctl lininfo)
	add_executable(${tool} ${tool}.c)
	target_link_libraries(${tool} PRIVATE lin_usb_host)
	target_compile_options(${tool} PRIVATE -Wall -Wextra)
endforeach()

# cmake --install build                    -> /usr/local/bin (needs sudo)
# cmake --install build --prefix ~/.local  -> ~/.local/bin (no sudo)
include(GNUInstallDirs)
install(TARGETS lindump linsend linctl lininfo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
