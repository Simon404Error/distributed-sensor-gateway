# Monitor is a standalone HTML dashboard served by the gateway's HTTP server.
# No C++ build target needed; this CMakeLists exists for project completeness.

add_custom_target(monitor_dashboard
    COMMAND ${CMAKE_COMMAND} -E echo "Dashboard: monitor/dashboard.html"
    COMMENT "Monitor dashboard is a static HTML file"
)
