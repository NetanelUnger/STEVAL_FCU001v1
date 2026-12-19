set(ST "${CMAKE_CURRENT_LIST_DIR}/../ST_Drone_FCU_F401/STM32 FW Project/Official release - 170120")
set(HCI "${ST}/Middlewares/ST/STM32_BlueNRG/SimpleBlueNRG_HCI")
if(NOT EXISTS "${HCI}/includes/hci.h")
  message(FATAL_ERROR "Initialize Firmware/ST_Drone_FCU_F401 with git submodule update --init")
endif()

# The SPBTLE-RF runs the controller and GATT server. Use ST's ACI command
# encoders, but keep the old vector table, IRQ handler and HAL out of Zephyr.
set(shared "${CMAKE_CURRENT_BINARY_DIR}/fcu")
configure_file("${ST}/Inc/uuid_ble_service.h" "${shared}/uuid_ble_service.h" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/../Bench/battery.h" "${shared}/battery.h" COPYONLY)
target_include_directories(app PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src" "${HCI}/includes" "${shared}")
target_sources(app PRIVATE
  "${CMAKE_CURRENT_LIST_DIR}/src/telemetry.c"
  "${CMAKE_CURRENT_LIST_DIR}/src/radio.c"
  "${CMAKE_CURRENT_LIST_DIR}/src/transport.c"
  "${HCI}/utils/osal.c")
foreach(unit gap gatt hal l2cap)
  target_sources(app PRIVATE "${HCI}/hci/controller/bluenrg_${unit}_aci.c")
endforeach()
