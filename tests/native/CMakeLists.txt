# 文档、导出适配、菜单和脚本分别构建。夹具只取 Loom 已有的文档和 Qt 工厂。
set(sample "${LOOM_SOURCE}/tests/host/live")
function(sample_package name source)
    set(target sample_${name})
    set(id "org.loom.test.${name}")
    plugin_runtime_add_qt_plugin(${target} SOURCE "${sample}/fixture.cpp" SOURCES "${source}"
        MODULE_ID "${id}" PLUGIN_ID "${id}" MODULE_VERSION 1.0.0)
    target_include_directories(${target} PRIVATE "${sample}")
    set(package "${CMAKE_CURRENT_BINARY_DIR}/${target}.json")
    file(CONFIGURE OUTPUT "${package}" CONTENT [=[
{"formatVersion":2,"kind":"business","name":"Sample @name@","publisher":"Loom Tests","lifecycle":"recreate"}
]=] @ONLY)
    plugin_runtime_add_extension_package(${target} PACKAGE_JSON "${package}")
    add_dependencies(sample_packages ${target}_package)
endfunction()

add_custom_target(sample_packages ALL)
sample_package(document "${sample}/document.cpp")
sample_package(export export.cpp)
sample_package(stats stats.cpp)
sample_package(menu client.cpp)
sample_package(script client.cpp)
target_link_libraries(sample_export PRIVATE Loom::Publication)
target_link_libraries(sample_stats PRIVATE Loom::Publication)
target_link_libraries(sample_script PRIVATE Loom::Contracts)
target_compile_definitions(sample_menu PRIVATE LOOM_MENU)
target_link_libraries(sample_menu PRIVATE Loom::Contracts PluginRuntime::Ui)
