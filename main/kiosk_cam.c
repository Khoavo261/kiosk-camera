#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "kiosk_cam.h"
#include "kiosk_board.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"

static const char *TAG = "kiosk_cam";

#define CAP_BUF_COUNT 2

static struct {
    int cap_fd;
    int m2m_fd;
    uint8_t *cap_buf[CAP_BUF_COUNT];
    uint32_t cap_buf_len[CAP_BUF_COUNT];
    uint8_t *jpeg_buf;     /* buffer MMAP cua HW JPEG */
    uint32_t jpeg_buf_len;
    uint8_t *out_buf;      /* ban sao JPEG tra ve cho nguoi goi (PSRAM) */
    uint32_t width;
    uint32_t height;
    uint32_t pixfmt;
    bool ready;
} s_cam = {.cap_fd = -1, .m2m_fd = -1};

#define XIOCTL(fd, req, arg)                                                         \
    do {                                                                             \
        if (ioctl((fd), (req), (arg)) != 0) {                                        \
            ESP_LOGE(TAG, "%s that bai (errno=%d)", #req, errno);                    \
            return ESP_FAIL;                                                         \
        }                                                                            \
    } while (0)

static esp_err_t setup_capture(void)
{
    s_cam.cap_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (s_cam.cap_fd < 0) {
        ESP_LOGE(TAG, "Khong mo duoc %s (errno=%d)", ESP_VIDEO_MIPI_CSI_DEVICE_NAME, errno);
        return ESP_FAIL;
    }

    struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    XIOCTL(s_cam.cap_fd, VIDIOC_G_FMT, &fmt);
    s_cam.width = fmt.fmt.pix.width;
    s_cam.height = fmt.fmt.pix.height;

    /* Chon pixel format ma ISP xuat ra va HW JPEG nhan duoc */
    static const uint32_t candidates[] = {V4L2_PIX_FMT_RGB565, V4L2_PIX_FMT_YUV422P, V4L2_PIX_FMT_RGB24};
    bool ok = false;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]) && !ok; i++) {
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = s_cam.width;
        fmt.fmt.pix.height = s_cam.height;
        fmt.fmt.pix.pixelformat = candidates[i];
        if (ioctl(s_cam.cap_fd, VIDIOC_S_FMT, &fmt) == 0 && fmt.fmt.pix.pixelformat == candidates[i]) {
            s_cam.pixfmt = candidates[i];
            ok = true;
        }
    }
    if (!ok) {
        ESP_LOGE(TAG, "Khong tim thay pixel format tuong thich HW JPEG.");
        return ESP_FAIL;
    }

    struct v4l2_requestbuffers req = {
        .count = CAP_BUF_COUNT,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    XIOCTL(s_cam.cap_fd, VIDIOC_REQBUFS, &req);

    for (int i = 0; i < CAP_BUF_COUNT; i++) {
        struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index = i,
        };
        XIOCTL(s_cam.cap_fd, VIDIOC_QUERYBUF, &buf);
        s_cam.cap_buf[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_cam.cap_fd, buf.m.offset);
        ESP_RETURN_ON_FALSE(s_cam.cap_buf[i] != NULL && s_cam.cap_buf[i] != MAP_FAILED, ESP_ERR_NO_MEM, TAG, "mmap cap");
        s_cam.cap_buf_len[i] = buf.length;
        XIOCTL(s_cam.cap_fd, VIDIOC_QBUF, &buf);
    }
    return ESP_OK;
}

static esp_err_t setup_jpeg(void)
{
    s_cam.m2m_fd = open(ESP_VIDEO_JPEG_DEVICE_NAME, O_RDONLY);
    if (s_cam.m2m_fd < 0) {
        ESP_LOGE(TAG, "Khong mo duoc HW JPEG %s (errno=%d)", ESP_VIDEO_JPEG_DEVICE_NAME, errno);
        return ESP_FAIL;
    }

    struct v4l2_ext_control ctrl = {
        .id = V4L2_CID_JPEG_COMPRESSION_QUALITY,
        .value = CONFIG_KIOSK_JPEG_QUALITY,
    };
    struct v4l2_ext_controls ctrls = {
        .ctrl_class = V4L2_CID_JPEG_CLASS,
        .count = 1,
        .controls = &ctrl,
    };
    if (ioctl(s_cam.m2m_fd, VIDIOC_S_EXT_CTRLS, &ctrls) != 0) {
        ESP_LOGW(TAG, "Khong cai dat duoc JPEG quality, dung mac dinh.");
    }

    /* Dau vao (OUTPUT): anh tho tu camera */
    struct v4l2_format fmt = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT};
    fmt.fmt.pix.width = s_cam.width;
    fmt.fmt.pix.height = s_cam.height;
    fmt.fmt.pix.pixelformat = s_cam.pixfmt;
    XIOCTL(s_cam.m2m_fd, VIDIOC_S_FMT, &fmt);

    /* Dau ra (CAPTURE): JPEG */
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = s_cam.width;
    fmt.fmt.pix.height = s_cam.height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_JPEG;
    XIOCTL(s_cam.m2m_fd, VIDIOC_S_FMT, &fmt);

    struct v4l2_requestbuffers req = {
        .count = 1,
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .memory = V4L2_MEMORY_USERPTR,
    };
    XIOCTL(s_cam.m2m_fd, VIDIOC_REQBUFS, &req);

    memset(&req, 0, sizeof(req));
    req.count = 1;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    XIOCTL(s_cam.m2m_fd, VIDIOC_REQBUFS, &req);

    struct v4l2_buffer jbuf = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
        .index = 0,
    };
    XIOCTL(s_cam.m2m_fd, VIDIOC_QUERYBUF, &jbuf);
    s_cam.jpeg_buf = mmap(NULL, jbuf.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_cam.m2m_fd, jbuf.m.offset);
    ESP_RETURN_ON_FALSE(s_cam.jpeg_buf != NULL && s_cam.jpeg_buf != MAP_FAILED, ESP_ERR_NO_MEM, TAG, "mmap jpeg");
    s_cam.jpeg_buf_len = jbuf.length;
    XIOCTL(s_cam.m2m_fd, VIDIOC_QBUF, &jbuf);

    s_cam.out_buf = heap_caps_malloc(s_cam.jpeg_buf_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(s_cam.out_buf, ESP_ERR_NO_MEM, TAG, "malloc out_buf");

    int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    XIOCTL(s_cam.m2m_fd, VIDIOC_STREAMON, &type);
    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    XIOCTL(s_cam.m2m_fd, VIDIOC_STREAMON, &type);
    return ESP_OK;
}

esp_err_t kiosk_cam_init(void)
{
    ESP_LOGI(TAG, "Khoi tao OV5647 MIPI-CSI dung chung I2C0 (SCL=%d, SDA=%d)...",
             CONFIG_KIOSK_I2C_SCL_GPIO, CONFIG_KIOSK_I2C_SDA_GPIO);

    static esp_video_init_csi_config_t csi_cfg = {
        .sccb_config = {
            .init_sccb = false,
            .freq = 100000,
        },
        .reset_pin = -1,
        .pwdn_pin = -1,
    };
    csi_cfg.sccb_config.i2c_handle = kiosk_board_i2c_bus();
    esp_video_init_config_t video_cfg = {
        .csi = &csi_cfg,
    };
    ESP_RETURN_ON_ERROR(esp_video_init(&video_cfg), TAG, "esp_video_init");

    ESP_RETURN_ON_ERROR(setup_capture(), TAG, "setup_capture");
    ESP_RETURN_ON_ERROR(setup_jpeg(), TAG, "setup_jpeg");

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    XIOCTL(s_cam.cap_fd, VIDIOC_STREAMON, &type);

    s_cam.ready = true;
    ESP_LOGI(TAG, "OV5647 san sang: %lux%lu (fmt=0x%08lx)",
             (unsigned long)s_cam.width, (unsigned long)s_cam.height, (unsigned long)s_cam.pixfmt);
    return ESP_OK;
}

esp_err_t kiosk_cam_capture_jpeg(const uint8_t **jpg, size_t *len)
{
    ESP_RETURN_ON_FALSE(s_cam.ready, ESP_ERR_INVALID_STATE, TAG, "camera chua san sang");

    /* 0. Bo cac khung hinh cu dang nam san trong hang doi (chup tu luc gui anh truoc)
     *    de lan nay lay dung khung hinh moi nhat -> het tre hinh */
    for (int i = 0; i < CAP_BUF_COUNT; i++) {
        struct v4l2_buffer old = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
        };
        XIOCTL(s_cam.cap_fd, VIDIOC_DQBUF, &old);
        XIOCTL(s_cam.cap_fd, VIDIOC_QBUF, &old);
    }

    /* 1. Lay 1 khung hinh tu camera */
    struct v4l2_buffer cbuf = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    XIOCTL(s_cam.cap_fd, VIDIOC_DQBUF, &cbuf);

    /* 2. Dua khung hinh vao HW JPEG */
    struct v4l2_buffer in = {
        .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
        .memory = V4L2_MEMORY_USERPTR,
        .index = 0,
        .m.userptr = (unsigned long)s_cam.cap_buf[cbuf.index],
        .length = cbuf.bytesused ? cbuf.bytesused : s_cam.cap_buf_len[cbuf.index],
        .bytesused = cbuf.bytesused,
    };
    esp_err_t ret = ESP_OK;
    bool in_queued = true;
    if (ioctl(s_cam.m2m_fd, VIDIOC_QBUF, &in) != 0) {
        ESP_LOGE(TAG, "QBUF JPEG input that bai (errno=%d)", errno);
        ret = ESP_FAIL;
        in_queued = false;
    }

    /* 3. Lay ket qua JPEG */
    struct v4l2_buffer out = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ret == ESP_OK && ioctl(s_cam.m2m_fd, VIDIOC_DQBUF, &out) == 0) {
        size_t n = out.bytesused <= s_cam.jpeg_buf_len ? out.bytesused : s_cam.jpeg_buf_len;
        memcpy(s_cam.out_buf, s_cam.jpeg_buf, n);
        *jpg = s_cam.out_buf;
        *len = n;
        ioctl(s_cam.m2m_fd, VIDIOC_QBUF, &out);
    } else if (ret == ESP_OK) {
        ESP_LOGE(TAG, "DQBUF JPEG output that bai (errno=%d)", errno);
        ret = ESP_FAIL;
    }
    if (in_queued) {
        ioctl(s_cam.m2m_fd, VIDIOC_DQBUF, &in);
    }

    /* 4. Tra buffer lai cho camera */
    ioctl(s_cam.cap_fd, VIDIOC_QBUF, &cbuf);
    return ret;
}
