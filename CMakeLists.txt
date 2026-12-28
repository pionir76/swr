cmake_minimum_required(VERSION 3.16)

project(swr LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# System Version / Revision / last update date
# ---------------------------------------------------------------------------
set(SR_VERSION 1)
set(SR_REVISION 0)
set(SR_ZCODE 0)
set(SR_SCHEMA_VERSION 1)
# Yocto pins SOURCE_DATE_EPOCH (reproducible builds) and string(TIMESTAMP)
# follows it, which froze the date at the recipe's first build. Use the real
# clock; cmake/buildinfo.cmake does the same for the build time.
unset(ENV{SOURCE_DATE_EPOCH})
string(TIMESTAMP SR_LAST_UPDATE_DATE "%Y-%m-%d")   # cmake 실행 시 자동 설정

# ---------------------------------------------------------------------------
# File paths (configurable at cmake-configure time)
#   cmake -DSR_CONFIG_FILE=/custom/path/config.xml ...
# ---------------------------------------------------------------------------
set(SR_CONFIG_FILE       "/etc/swr/config.json"              CACHE STRING "Config file path")
set(SR_DB_FILE           "/var/lib/swr/smartroute.db"        CACHE STRING "Database file path")
# Keep the log DB on flash: /var/log is tmpfs on the device and loses it at power-off.
set(SR_LOG_FILE          "/var/lib/swr/smartroute_log.db"    CACHE STRING "Log database file path")
set(SR_RESTORE_TEMP_DIR  "/tmp/swr_restore"                  CACHE STRING "Restore temp directory")
set(SR_TFILE_DIR         "/trend_data"                       CACHE STRING "Trend file storage directory")

set(SR_LOG_PRINT     1                    CACHE STRING "Enable log print: 0 or 1")
set(SR_MAX_LOG_LINES 10000                CACHE STRING "Maximum log lines")
set(SR_MAX_DEVICES   10                   CACHE STRING "Maximum devices")
set(SR_MAX_REGISTERS 500                 CACHE STRING "Maximum registers, all devices together")
set(SR_MAX_MODBUS_CLIENTS 4              CACHE STRING "Maximum Modbus TCP server connections")
set(SR_MAX_WEB_SESSIONS 4               CACHE STRING "Maximum web logins at a time")
set(SR_API_PORT      8080                 CACHE STRING "Qt HTTP API port")

message(STATUS "SR_CONFIG_FILE      : ${SR_CONFIG_FILE}")
message(STATUS "SR_DB_FILE          : ${SR_DB_FILE}")
message(STATUS "SR_LOG_FILE         : ${SR_LOG_FILE}")
message(STATUS "SR_RESTORE_TEMP_DIR : ${SR_RESTORE_TEMP_DIR}")
message(STATUS "SR_TFILE_DIR        : ${SR_TFILE_DIR}")

message(STATUS "SR_LOG_PRINT     : ${SR_LOG_PRINT}")
message(STATUS "SR_MAX_LOG_LINES : ${SR_MAX_LOG_LINES}")
message(STATUS "SR_MAX_DEVICES   : ${SR_MAX_DEVICES}")
message(STATUS "SR_MAX_REGISTERS : ${SR_MAX_REGISTERS}")
message(STATUS "SR_MAX_MODBUS_CLIENTS : ${SR_MAX_MODBUS_CLIENTS}")
message(STATUS "SR_MAX_WEB_SESSIONS : ${SR_MAX_WEB_SESSIONS}")
message(STATUS "SR_API_PORT      : ${SR_API_PORT}") 

MESSAGE(STATUS "SR_VERSION        : ${SR_VERSION}")
MESSAGE(STATUS "SR_REVISION       : ${SR_REVISION}")
MESSAGE(STATUS "SR_ZCODE          : ${SR_ZCODE}")
MESSAGE(STATUS "SR_SCHEMA_VERSION : ${SR_SCHEMA_VERSION}")
MESSAGE(STATUS "SR_LAST_UPDATE_DATE : ${SR_LAST_UPDATE_DATE}")


find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS
  Core
  Network
  HttpServer
  SerialPort
  SerialBus
  Sql)

find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS
  Core
  Network
  HttpServer
  SerialPort
  SerialBus
  Sql)

# QZipWriter/QZipReader (backup ZIP) are Qt private API. From Qt 6.10 the
# private targets live in separate packages; before that they come with Core.
if(Qt${QT_VERSION_MAJOR}_VERSION VERSION_GREATER_EQUAL 6.10)
  find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS CorePrivate)
endif()

add_executable(swr
  main.cpp

  utils/Logger.h
  utils/Logger.cpp
  utils/SystemMonitor.h utils/SystemMonitor.cpp
  data_collection/database/DeviceDatabase.h data_collection/database/DeviceDatabase.cpp
  data_collection/model/DeviceModels.h
  data_collection/store/RegisterTable.h data_collection/store/RegisterTable.cpp
  data_collection/model/UnifiedRegister.h
  data_collection/polling/PollingManager.h data_collection/polling/PollingManager.cpp
  data_collection/polling/SerialWorker.h data_collection/polling/SerialWorker.cpp
  data_collection/polling/TcpWorker.h data_collection/polling/TcpWorker.cpp
  data_collection/store/DeviceList.h data_collection/store/DeviceList.cpp
  api/ApiServer.h api/ApiServer.cpp
  hmi/HmiExpr.h hmi/HmiExpr.cpp
  data_collection/processor/DataCollector.h data_collection/processor/DataCollector.cpp
  data_collection/comm/modbus/ModbusASCIIClient.h data_collection/comm/modbus/ModbusASCIIClient.cpp
  data_collection/comm/modbus/ModbusRTUClient.h data_collection/comm/modbus/ModbusRTUClient.cpp
  data_collection/comm/modbus/ModbusTCPClient.h data_collection/comm/modbus/ModbusTCPClient.cpp
  data_collection/comm/pclink/PcLinkClient.h data_collection/comm/pclink/PcLinkClient.cpp
  data_collection/comm/pclink/PcLinkFrame.h data_collection/comm/pclink/PcLinkFrame.cpp
  data_collection/comm/IDeviceClient.h
  data_collection/comm/SerialBus.h data_collection/comm/SerialBus.cpp
  data_collection/comm/DeviceClientFactory.h data_collection/comm/DeviceClientFactory.cpp
  data_collection/comm/RegisterExecutor.h data_collection/comm/RegisterExecutor.cpp
  data_collection/comm/pclink/PcLinkSumTCPClient.h data_collection/comm/pclink/PcLinkSumTCPClient.cpp
  config/AppConfig.h config/AppConfig.cpp
  config/SystemConfig.h config/SystemConfig.cpp
  utils/NetworkPorts.h utils/NetworkPorts.cpp
  utils/NetworkSettings.h utils/NetworkSettings.cpp
  utils/PasswordHash.h utils/PasswordHash.cpp
  utils/BuildInfo.h utils/BuildInfo.cpp
  utils/FrontPanel.h utils/FrontPanel.cpp
  modbus_server/ModbusTcpServer.h modbus_server/ModbusTcpServer.cpp
  maintenance/BackupModels.h
  maintenance/BackupManager.h maintenance/BackupManager.cpp
  maintenance/RestoreManager.h maintenance/RestoreManager.cpp
  maintenance/FirmwareUpdate.h maintenance/FirmwareUpdate.cpp
  TrendHandler/TrendFileWriter.h   TrendHandler/TrendFileWriter.cpp
  TrendHandler/TrendFileRecorder.h TrendHandler/TrendFileRecorder.cpp
  TrendHandler/TrendFileReader.h   TrendHandler/TrendFileReader.cpp

)

target_link_libraries(
  swr
  Qt${QT_VERSION_MAJOR}::Core
  Qt${QT_VERSION_MAJOR}::CorePrivate
  Qt${QT_VERSION_MAJOR}::Network
  Qt${QT_VERSION_MAJOR}::HttpServer
  Qt${QT_VERSION_MAJOR}::SerialPort
  Qt${QT_VERSION_MAJOR}::SerialBus
  Qt${QT_VERSION_MAJOR}::Sql
)

# ---------------------------------------------------------------------------
# Shoud be place behind of add_executable(..) Compile-time path definitions
# ---------------------------------------------------------------------------
target_compile_definitions(swr PRIVATE
    SR_CONFIG_FILE="${SR_CONFIG_FILE}"
    SR_DB_FILE="${SR_DB_FILE}"
    SR_LOG_FILE="${SR_LOG_FILE}"
    SR_RESTORE_TEMP_DIR="${SR_RESTORE_TEMP_DIR}"
    SR_TFILE_DIR="${SR_TFILE_DIR}"

    SR_LOG_PRINT=${SR_LOG_PRINT}
    SR_MAX_LOG_LINES=${SR_MAX_LOG_LINES}
    SR_MAX_DEVICES=${SR_MAX_DEVICES}
    SR_MAX_REGISTERS=${SR_MAX_REGISTERS}
    SR_MAX_MODBUS_CLIENTS=${SR_MAX_MODBUS_CLIENTS}
    SR_MAX_WEB_SESSIONS=${SR_MAX_WEB_SESSIONS}
    SR_API_PORT=${SR_API_PORT}

    SR_VERSION="${SR_VERSION}"
    SR_REVISION="${SR_REVISION}"
    SR_ZCODE="${SR_ZCODE}"
    SR_SCHEMA_VERSION=${SR_SCHEMA_VERSION}
    SR_LAST_UPDATE_DATE="${SR_LAST_UPDATE_DATE}"
)

# ---------------------------------------------------------------------------
# Build info: the git commit, refreshed on every build (see cmake/buildinfo.cmake)
# ---------------------------------------------------------------------------
set(SR_BUILDINFO_HEADER "${CMAKE_BINARY_DIR}/generated/buildinfo.h")
add_custom_target(swr_buildinfo
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${SR_BUILDINFO_HEADER}
            -P ${CMAKE_SOURCE_DIR}/cmake/buildinfo.cmake
    BYPRODUCTS ${SR_BUILDINFO_HEADER}
    COMMENT "Updating build info")
add_dependencies(swr swr_buildinfo)
target_include_directories(swr PRIVATE ${CMAKE_BINARY_DIR}/generated)

include(GNUInstallDirs)
install(TARGETS swr
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

option(SR_INIT_DATABASE_SCHEMA "Init data-base schema on startup" OFF)

# compile-time option to initialize the database schema on startup. This is useful for development and testing purposes, 
# but should be disabled in production environments to prevent accidental data loss or corruption. 
# ex) cmake -DSR_INIT_DATABASE_SCHEMA=1 ..

if(SR_INIT_DATABASE_SCHEMA)
    target_compile_definitions(swr PRIVATE SR_INIT_DATABASE_SCHEMA)
endif()

# The web UI reaches the API through lighttpd (/api -> 127.0.0.1:8080), so the
# product listens on the loopback only and sends no CORS headers. Development
# builds that call the API straight from a PC (Live Server, scripts) set this OFF:
# cmake -DSR_API_LOCAL_ONLY=OFF ..
option(SR_API_LOCAL_ONLY "API listens on 127.0.0.1 only, no CORS headers (OFF = DEV: all interfaces + CORS)" ON)
if(SR_API_LOCAL_ONLY)
    target_compile_definitions(swr PRIVATE SR_API_LOCAL_ONLY)
else()
    message(WARNING "SR_API_LOCAL_ONLY is OFF: API open on every interface with CORS — DEV BUILD ONLY")
endif()

# Production test mode (TCP 5000 on the service port, see
# document/SWR100_testmode_spec_v0.1_261223.pdf). Left out of the first
# production image; added later by a firmware update built with -DSR_TEST_MODE=ON.
option(SR_TEST_MODE "Production test mode server (TCP 5000 on the service port)" OFF)
if(SR_TEST_MODE)
    target_sources(swr PRIVATE testmode/TestModeServer.h testmode/TestModeServer.cpp)
    target_compile_definitions(swr PRIVATE SR_TEST_MODE)
    message(STATUS "SR_TEST_MODE     : ON (production test server on TCP 5000)")
endif()

option(SR_TREND_DEV_TESTDATA "DEV ONLY: Enable synthetic sine-wave trend data at 1s interval" OFF)
if(SR_TREND_DEV_TESTDATA)
    target_compile_definitions(swr PRIVATE SR_TREND_DEV_TESTDATA)
    message(WARNING "SR_TREND_DEV_TESTDATA enabled — DEV BUILD ONLY, do NOT use in production")
endif()

