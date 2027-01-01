# The firmware's web server, commands and flash storage in the ESP32 emulator, with its
# Ethernet instead of Wi-Fi: to try the web page without the hand. The password is printed.
#   idf.py build
#   (cd build && esptool.py --chip esp32 merge_bin --fill-flash-size 4MB -o flash.bin @flash_args)
#   qemu-system-xtensa -nographic -machine esp32 -drive file=build/flash.bin,if=mtd,format=raw \
#     -nic user,model=open_eth,hostfwd=tcp::8080-:80
# then open http://localhost:8080
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hand_qemu)
