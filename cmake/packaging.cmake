# Packaging with CPack (track 6). Linux: a Debian package.
#   cmake --build --preset linux-gcc && (cd build/linux-gcc && cpack -G DEB)
#   sudo apt install ./build/linux-gcc/chesscpp_0.2.0_amd64.deb
# Everything with an install() rule goes into the package.

set(CPACK_PACKAGE_NAME "chesscpp")
set(CPACK_PACKAGE_VENDOR "ChessCpp")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")  # MAJOR.MINOR.PATCH (tools/release.sh bumps it)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "ChessCpp analysis daemon, client and evaluation plugins")
set(CPACK_PACKAGE_DESCRIPTION
    "chess_analyzerd serves chess analysis (UCI engine, opening book, evaluation plugins) over a Unix socket, started by systemd socket activation. chess_analyze is its command-line client.")
set(CPACK_PACKAGE_CONTACT "ChessCpp maintainers <chesscpp@example.invalid>")
set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")  # FHS: packages own /usr; /usr/local is the admin's

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)      # chesscpp_0.2.0_amd64.deb
set(CPACK_DEBIAN_PACKAGE_SECTION "games")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)       # Depends: computed by dpkg-shlibdeps from the ELF NEEDED entries
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "stockfish")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${PROJECT_SOURCE_DIR}/packaging/deb/postinst"
    "${PROJECT_SOURCE_DIR}/packaging/deb/prerm"
    "${PROJECT_SOURCE_DIR}/packaging/deb/postrm")

include(CPack)
