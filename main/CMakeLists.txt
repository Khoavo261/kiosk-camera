# main khong khai bao REQUIRES -> tu dong phu thuoc moi component (ke ca managed components)
idf_component_register(
    SRCS
        "main.c"
        "kiosk_board.c"
        "kiosk_net.c"
        "kiosk_eth.c"
        "kiosk_wifi.c"
        "kiosk_audio.c"
        "kiosk_cam.c"
        "kiosk_http.c"
    INCLUDE_DIRS ".")
