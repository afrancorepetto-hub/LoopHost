cmake_minimum_required(VERSION 3.22)
project(LoopHost VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE: se descarga sola, o se puede apuntar a una copia local con -DJUCE_DIR=...
set(JUCE_DIR "" CACHE PATH "Carpeta local de JUCE (opcional)")
if(JUCE_DIR)
    add_subdirectory(${JUCE_DIR} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.10
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# ASIO (Windows): pasar la carpeta del ASIO SDK de Steinberg con -DASIO_SDK_DIR=...
option(LOOPHOST_NO_LTO "Desactivar LTO (compila mas rapido)" OFF)

set(ASIO_SDK_DIR "" CACHE PATH "Carpeta del ASIO SDK de Steinberg (opcional, solo Windows)")

juce_add_gui_app(LoopHost
    PRODUCT_NAME "LoopHost"
    COMPANY_NAME "Antonio"
    VERSION ${PROJECT_VERSION})

target_sources(LoopHost PRIVATE
    Source/Main.cpp
    Source/LooperEngine.cpp
    Source/MainComponent.cpp)

target_compile_definitions(LoopHost PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:LoopHost,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:LoopHost,JUCE_VERSION>"
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=0
    JUCE_PLUGINHOST_AU=0
    JUCE_USE_WINRT_MIDI=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

if(WIN32 AND ASIO_SDK_DIR)
    if(EXISTS "${ASIO_SDK_DIR}/common/iasiodrv.h")
        message(STATUS "LoopHost: ASIO habilitado (${ASIO_SDK_DIR})")
        target_include_directories(LoopHost PRIVATE "${ASIO_SDK_DIR}/common")
        target_compile_definitions(LoopHost PRIVATE JUCE_ASIO=1)
    else()
        message(WARNING "No encuentro ${ASIO_SDK_DIR}/common/iasiodrv.h: se compila sin ASIO (queda WASAPI)")
    endif()
endif()

if(UNIX AND NOT APPLE)
    target_compile_definitions(LoopHost PRIVATE JUCE_JACK=0)
endif()

target_link_libraries(LoopHost
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_audio_devices
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        $<$<NOT:$<BOOL:${LOOPHOST_NO_LTO}>>:juce::juce_recommended_lto_flags>
        juce::juce_recommended_warning_flags)

# Test del núcleo del looper (no necesita placa de audio)
option(LOOPHOST_TESTS "Compilar los tests del looper" ON)
if(LOOPHOST_TESTS)
    juce_add_console_app(LoopCoreTest PRODUCT_NAME "LoopCoreTest")
    target_sources(LoopCoreTest PRIVATE Tests/LoopCoreTest.cpp)
    target_compile_definitions(LoopCoreTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(LoopCoreTest PRIVATE juce::juce_audio_basics PUBLIC juce::juce_recommended_config_flags)
endif()

# Test de integracion: el motor real cargando dos VST3 de prueba
# (un sinte y una ganancia). Ejecutar: EngineTest <carpeta de build>
option(LOOPHOST_ENGINE_TESTS "Compilar el test de integracion con plugins VST3 de prueba" ON)
if(LOOPHOST_ENGINE_TESTS)
    foreach(P TestSine TestGain)
        if(P STREQUAL "TestSine")
            set(_synth TRUE)
            set(_code Tsin)
        else()
            set(_synth FALSE)
            set(_code Tgan)
        endif()
        juce_add_plugin(${P}
            COMPANY_NAME "LoopHost Pruebas"
            PLUGIN_MANUFACTURER_CODE Lhpr
            PLUGIN_CODE ${_code}
            FORMATS VST3
            PRODUCT_NAME ${P}
            IS_SYNTH ${_synth}
            NEEDS_MIDI_INPUT TRUE
            COPY_PLUGIN_AFTER_BUILD FALSE)
        target_sources(${P} PRIVATE Tests/TestPlugins/${P}.cpp)
        target_compile_definitions(${P} PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(${P} PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)
    endforeach()

    juce_add_console_app(EngineTest PRODUCT_NAME "EngineTest")
    target_sources(EngineTest PRIVATE Tests/EngineTest.cpp Source/LooperEngine.cpp)
    target_include_directories(EngineTest PRIVATE Source)
    target_compile_definitions(EngineTest PRIVATE
        JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_LV2=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(EngineTest PRIVATE
        juce::juce_audio_utils juce::juce_audio_processors juce::juce_audio_devices juce::juce_gui_extra
        PUBLIC juce::juce_recommended_config_flags)
    add_dependencies(EngineTest TestSine_VST3 TestGain_VST3)
endif()
