# 公共头只引用下层 C 接口，产品无需包含第三方媒体头。
idf_component_register(SRCS "src/voice.cpp" "src/voice_connection.cpp" "src/voice_session_control.cpp"
    INCLUDE_DIRS "include"
    REQUIRES cubee_session cubee_rtc cubee_audio
    PRIV_REQUIRES esp_hw_support)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
