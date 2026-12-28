cmake_minimum_required(VERSION 3.21)
project(Grogar VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Quick Qml QuickControls2 WebSockets)
qt_standard_project_setup(REQUIRES 6.8)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GStreamer REQUIRED IMPORTED_TARGET gstreamer-1.0)
# webrtcbin и GstWebRTCRTPTransceiver (FEC на трансивере): pc-файл лежит
# в libgstreamer-plugins-bad1.0-dev (Debian) / gst-plugins-bad (MSYS2).
pkg_check_modules(GST_WEBRTC REQUIRED IMPORTED_TARGET gstreamer-webrtc-1.0)

# qml6d3d11sink (gst-plugins-bad) существует только под Windows,
# на Linux рендер идёт через qml6glsink (gst-plugins-good).
if(WIN32)
    set(GROGAR_VIDEO_SURFACE VideoSurfaceD3D11.qml)
else()
    set(GROGAR_VIDEO_SURFACE VideoSurfaceGL.qml)
endif()

configure_file(${GROGAR_VIDEO_SURFACE} ${CMAKE_CURRENT_BINARY_DIR}/VideoSurface.qml COPYONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/VideoSurface.qml
    PROPERTIES QT_RESOURCE_ALIAS VideoSurface.qml)

# Захват экрана на Linux: портал (Wayland, Qt6::DBus) и прямой захват X11
# через ximagesrc без портала (XFCE и прочие окружения без ScreenCast-бэкенда).
set(GROGAR_LINUX_SOURCES "")
if(NOT WIN32)
    find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
    pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
    set(GROGAR_LINUX_SOURCES
        ScreenCastPortal.h ScreenCastPortal.cpp
        X11Capture.h X11Capture.cpp)
endif()

qt_add_executable(Grogar
    main.cpp
    SignalingClient.h
    SignalingClient.cpp
    VideoSourceModel.h
    VideoSourceModel.cpp
    VideoPipeline.h
    VideoPipeline.cpp
    ${GROGAR_LINUX_SOURCES}
)

# Каталог модуля не должен совпадать с путём исполняемого файла: на Linux
# таргет Grogar и URI Grogar иначе сталкиваются в ${binary_dir}/Grogar.
qt_add_qml_module(Grogar
    URI Grogar
    VERSION 1.0
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/Grogar
    QML_FILES
        Main.qml
        SourcePicker.qml
        ${CMAKE_CURRENT_BINARY_DIR}/VideoSurface.qml
)

target_link_libraries(Grogar PRIVATE
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::WebSockets
    PkgConfig::GStreamer
    PkgConfig::GST_WEBRTC
)

# gst/webrtc — нестабильный API gst-plugins-bad, заголовок предупреждает без этого макроса.
target_compile_definitions(Grogar PRIVATE GST_USE_UNSTABLE_API)

if(NOT WIN32)
    target_link_libraries(Grogar PRIVATE Qt6::DBus PkgConfig::XCB)
    target_compile_definitions(Grogar PRIVATE GROGAR_HAVE_PORTAL GROGAR_HAVE_X11)
endif()

if(WIN32)
    target_link_libraries(Grogar PRIVATE user32 dwmapi)

    # Захват одного окна: WGC в MSYS2-сборке GStreamer нет, поэтому отдельный
    # хелпер отдаёт кадры через d3d11ipcsink, клиент принимает d3d11ipcsrc.
    pkg_check_modules(GST_APP REQUIRED IMPORTED_TARGET gstreamer-app-1.0)
    pkg_check_modules(GST_D3D11 REQUIRED IMPORTED_TARGET gstreamer-d3d11-1.0)
    add_executable(GrogarWgcHelper WIN32 WgcHelper.cpp)
    target_compile_definitions(GrogarWgcHelper PRIVATE GST_USE_UNSTABLE_API)
    target_link_libraries(GrogarWgcHelper PRIVATE
        PkgConfig::GStreamer PkgConfig::GST_APP PkgConfig::GST_D3D11
        d3d11 dxgi uuid runtimeobject user32)

    set(GROGAR_QT6D3D11_PLUGIN "" CACHE FILEPATH
        "Путь к libgstqt6d3d11.dll (по умолчанию ищется в third_party)")

    set(GROGAR_PLUGIN_FILE "${GROGAR_QT6D3D11_PLUGIN}")
    if(NOT GROGAR_PLUGIN_FILE)
        file(GLOB GROGAR_PLUGIN_CANDIDATES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/qt6d3d11/libgstqt6d3d11.dll"
            "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/gst-plugins-bad-*/build-qt6d3d11/ext/qt6d3d11/libgstqt6d3d11.dll")
        if(GROGAR_PLUGIN_CANDIDATES)
            list(GET GROGAR_PLUGIN_CANDIDATES 0 GROGAR_PLUGIN_FILE)
        endif()
    endif()

    if(GROGAR_PLUGIN_FILE)
        add_custom_command(TARGET Grogar POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Grogar>/gst-plugins"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${GROGAR_PLUGIN_FILE}" "$<TARGET_FILE_DIR:Grogar>/gst-plugins"
            COMMENT "Копирую плагин qml6d3d11 в gst-plugins")
    else()
        message(WARNING
            "libgstqt6d3d11.dll не найден: запусти tools/build_qt6d3d11_plugin.sh "
            "в shell MSYS2 CLANG64, иначе видео на Windows не заработает")
    endif()
endif()
