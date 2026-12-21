# 两个对照 DLL 复用正式工厂、状态协商与包策略。失败样本仅替换业务激活。
function(trace_fixture target version)
    set(id org.loom.platform.observability)
    plugin_runtime_add_qt_plugin(${target} SOURCE "${PROJECT_SOURCE_DIR}/native/trace_factory.cpp"
        MODULE_ID "${id}" PLUGIN_ID "${id}" MODULE_VERSION "${version}")
    # 两个版本沿用同名 DLL，分开 MSVC 并行链接写入的导入库和导出文件。
    set_target_properties(${target} PROPERTIES
        ARCHIVE_OUTPUT_NAME "${target}"
        OUTPUT_NAME loom_platform_observability)
    plugin_runtime_add_extension_package(${target}
        PACKAGE_JSON "${PROJECT_BINARY_DIR}/native/loom_platform_observability.json")
endfunction()

trace_fixture(update_next 0.2.2)
target_link_libraries(update_next PRIVATE Loom::Observability)
trace_fixture(update_failed 0.2.3)
target_sources(update_failed PRIVATE failure.cpp)
target_include_directories(update_failed PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(update_failed PRIVATE Loom::Contracts)
