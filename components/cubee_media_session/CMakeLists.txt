# 公共头只引用下层 C 接口，产品无需包含第三方媒体头。
idf_component_register(SRCS "src/media_session.c"
    INCLUDE_DIRS "include"
    REQUIRES cubee_board)
