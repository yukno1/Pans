file(GLOB_RECURSE PANS_SOURCES CONFIGURE_DEPENDS *.cpp *.cc *.c)
file(GLOB_RECURSE PANS_HEADERS CONFIGURE_DEPENDS *.hpp *.h)

add_library(pans STATIC ${PANS_SOURCES} ${PANS_HEADERS})

redefine_file_macro("${PANS_SOURCES}")

# 公共头文件使用 C++20；让下游目标通过 pans::pans 自动继承该要求。
target_compile_features(pans PUBLIC cxx_std_20)

target_include_directories(pans
    PUBLIC 
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(pans PUBLIC pans_options) # 继承所有编译/链接选项
target_link_libraries(pans PUBLIC Threads::Threads)

if(WIN32)
    target_link_libraries(pans PRIVATE dbghelp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(pans PRIVATE PkgConfig::PANS_LIBDW)
endif()

# system_utils.cpp 在非 Windows 平台使用 elfutils(libdwfl) 解析源码位置
# if(NOT WIN32)
#     find_library(LIBDW_LIBRARY dw REQUIRED)
#     find_library(LIBELF_LIBRARY elf REQUIRED)
#     target_link_libraries(pans PRIVATE ${LIBDW_LIBRARY} ${LIBELF_LIBRARY})
# endif()

target_link_libraries(pans PUBLIC yaml-cpp::yaml-cpp)
# target_link_libraries(pans PRIVATE Boost::context)

add_dependencies(pans pans_third_party_dependencies)

target_compile_options(pans PRIVATE
    # 主库需要更严格的警告
    $<$<OR:$<CXX_COMPILER_ID:GNU>, $<CXX_COMPILER_ID:CLANG>>:
        -Werror # 将所有警告转换为错误（主库严格要求）
        # -Wno-deprecated-declarations # 忽略已弃用的声明。如果需要，就保留
    >
)

install(TARGETS pans
    EXPORT pansTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(TARGETS pans_options EXPORT pansTargets)

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})