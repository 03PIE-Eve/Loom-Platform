# 五个服务分别装入一个 DLL，包内身份、工具链与宿主契约由安装版 SDK 填写。
function(loom_native name entry)
    string(TOLOWER "${name}" service)
    set(id "org.loom.platform.${service}")
    set(target "loom_platform_${service}")
    plugin_runtime_add_qt_plugin(${target} SOURCE factory.cpp SOURCES ../include/loom_platform/plugins.hpp ${ARGN}
        MODULE_ID "${id}" PLUGIN_ID "${id}" MODULE_VERSION "${PROJECT_VERSION}")
    target_compile_definitions(${target} PRIVATE LOOM_ENTRY=${entry})
    target_link_libraries(${target} PRIVATE Loom::${name})
    set(package "${CMAKE_CURRENT_BINARY_DIR}/${target}.json")
    file(CONFIGURE OUTPUT "${package}" CONTENT [=[
{"formatVersion":2,"kind":"service","name":"Loom @name@","publisher":"Loom","lifecycle":"recreate"}
]=] @ONLY)
    plugin_runtime_add_extension_package(${target} PACKAGE_JSON "${package}")
    add_dependencies(platform_packages ${target}_package)
endfunction()

add_custom_target(platform_packages ALL)
loom_native(Permission nativePlugin consent.cpp)
target_link_libraries(loom_platform_permission PRIVATE Qt5::Widgets)
loom_native(Capability nativePlugin directory.cpp)
loom_native(Task taskPlugin)
loom_native(Observability tracePlugin)
if(LOOM_BUILD_STORAGE)
    loom_native(Storage nativePlugin store.cpp)
endif()
