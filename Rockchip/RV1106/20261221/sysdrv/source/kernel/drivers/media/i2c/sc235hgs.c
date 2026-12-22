// SPDX-License-Identifier: GPL-2.0
/*
 * sc235hgs driver（星豚腕部 R1）
 *
 * 以 Rockchip sc2336 驱动（Copyright (C) 2022 Rockchip Electronics Co., Ltd.）为框架改写。
 * 中彩 XT01 V01P08_20261120 (0x301f=0x6d), 24 MHz MCLK, 2 x 864 Mbps.
 * 1600x1200 RAW10 BGGR. 108 MHz / 1200 ticks = 90000 lines/s.
 * VTS 4500/3000/1500 for 20/30/60 fps.
 */

#include <linux/clk.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/gcd.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/sysfs.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/rk-camera-module.h>
#include <linux/rk-preisp.h>
#include <media/media-entity.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-subdev.h>

#define DRIVER_VERSION			KERNEL_VERSION(0, 0x03, 0x00)

#define SC235HGS_NAME			"sc235hgs"
#define SC235HGS_LANES			2
#define SC235HGS_BITS_PER_SAMPLE	10
/* 0x320c/d counts sensor ticks. V4L2 reports the line length in pixels. */
#define SC235HGS_HTS                    1200
#define SC235HGS_LINE_RATE              90000
#define SC235HGS_LINE_PIXELS            1920
#define SC235HGS_PIXEL_RATE             (SC235HGS_LINE_PIXELS * SC235HGS_LINE_RATE)
#define SC235HGS_VTS_MIN                (SC235HGS_LINE_RATE / 60)
#define SC235HGS_LINK_FREQ              ((s64)SC235HGS_PIXEL_RATE * \
					 SC235HGS_BITS_PER_SAMPLE / (2 * SC235HGS_LANES))

/*
 * 外触发（手册第 2.2～2.4 节）。FSIN 由单片机 PC7（TIM3_CH2）送到模组 EFSYNC，上升沿有效，
 * 脉宽要大于 4 个 MCLK 周期。模式在下一次开流时生效，运行中可改：
 *   echo 2 > /sys/module/sc235hgs/parameters/trigger_mode
 * 0 自由运行（默认）
 * 1 连续触发：上升沿开始读出（= 本帧曝光结束）。触发周期须略长于配置帧长：
 *   VTS < 触发周期（行） < VTS + RB 行。RB 行数由 trigger_rb 给，中彩表里是 0，必须改
 * 2 单帧触发：上升沿开始曝光，曝光完自动读出；帧率由触发决定，
 *   上限 1 /(曝光 + 读出)。VTS 按手册写 0x7fff
 * 3 Slave：曝光时间 = 触发脉宽 - 3 行。手册写“如需配置请联系 FAE”，这里只开总开关，算实验
 */
static int trigger_mode;
module_param(trigger_mode, int, 0644);
MODULE_PARM_DESC(trigger_mode, "0 free run, 1 continuous trigger, 2 single-frame trigger, 3 slave (experimental)");
static int trigger_rb = 32;
module_param(trigger_rb, int, 0644);
MODULE_PARM_DESC(trigger_rb, "RB rows for continuous trigger mode (trigger window width)");

#define SC235HGS_REG_TRIG_EN		0x3222	/* [0] 连续触发 */
#define SC235HGS_REG_TRIG_CTRL		0x3223	/* [3] 1 = VTS 自动计算关；[7] 0 = 单帧触发曝光使能 */
#define SC235HGS_REG_TRIG_SINGLE	0x3225	/* [2] 单帧触发 */
#define SC235HGS_REG_TRIG_RB_H		0x3230
#define SC235HGS_REG_TRIG_RB_L		0x3231
#define SC235HGS_REG_SLAVE		0x3282	/* [3] Slave 模式 */
#define SC235HGS_REG_EXP_IMMEDIATE	0x3363	/* [4] 1 = 曝光寄存器立刻生效 */
#define SC235HGS_VTS_TRIGGER_SINGLE	0x7fff

#define CHIP_ID				0xcb6d
#define SC235HGS_REG_CHIP_ID		0x3107

/* 235 的软复位和开流寄存器在 0x2103、0x2100（不是 SC2336 的 0x0103、0x0100） */
#define SC235HGS_REG_CTRL_MODE		0x2100
#define SC235HGS_MODE_SW_STANDBY	0x0
#define SC235HGS_MODE_STREAMING		BIT(0)

/* 曝光 {0x3e00[3:0], 0x3e01, 0x3e02[7:4]}，单位一行；手册 2.6.1 上限 VTS-6 */
#define SC235HGS_REG_EXPOSURE_H		0x3e00
#define SC235HGS_REG_EXPOSURE_M		0x3e01
#define SC235HGS_REG_EXPOSURE_L		0x3e02
/* VTS-6 stretched frames by 7 lines on R1. Keep the tested 60 fps margin. */
#define SC235HGS_EXPOSURE_MARGIN	18
#define SC235HGS_EXPOSURE_MIN		1
#define SC235HGS_EXPOSURE_STEP		1
#define SC235HGS_VTS_MAX		0x7fff

/* 增益：0x3e03[3]=1（表里是 0x0b）时按手册表 2-8/2-9 查档 */
#define SC235HGS_REG_DIG_GAIN		0x3e06
#define SC235HGS_REG_DIG_FINE_GAIN	0x3e07
#define SC235HGS_REG_ANA_GAIN		0x3e08
#define SC235HGS_REG_ANA_FINE_GAIN	0x3e09
/* 控件单位 1/32 倍：0x20 = 1 倍 */
#define SC235HGS_GAIN_MIN		0x20
#define SC235HGS_GAIN_MAX		(72 * 32)
#define SC235HGS_GAIN_STEP		1
#define SC235HGS_GAIN_DEFAULT		0x20

#define SC235HGS_REG_TEST_PATTERN	0x4501
#define SC235HGS_TEST_PATTERN_BIT_MASK	BIT(3)

#define SC235HGS_REG_VTS_H		0x320e
#define SC235HGS_REG_VTS_L		0x320f

#define SC235HGS_FLIP_MIRROR_REG	0x3221

#define SC235HGS_FETCH_EXP_H(VAL)	(((VAL) >> 12) & 0xF)
#define SC235HGS_FETCH_EXP_M(VAL)	(((VAL) >> 4) & 0xFF)
#define SC235HGS_FETCH_EXP_L(VAL)	(((VAL) & 0xF) << 4)

#define SC235HGS_FETCH_MIRROR(VAL, ENABLE)	(ENABLE ? VAL | 0x06 : VAL & 0xf9)
#define SC235HGS_FETCH_FLIP(VAL, ENABLE)	(ENABLE ? VAL | 0x60 : VAL & 0x9f)

#define REG_DELAY			0xFFFE
#define REG_NULL			0xFFFF

#define SC235HGS_REG_VALUE_08BIT	1
#define SC235HGS_REG_VALUE_16BIT	2
#define SC235HGS_REG_VALUE_24BIT	3


/* 下标固定：上电时按 DOVDD → DVDD → AVDD 的顺序逐个开（手册图 1-5） */
enum { SUP_DOVDD, SUP_DVDD, SUP_AVDD, SC235HGS_NUM_SUPPLIES };

static const char * const sc235hgs_supply_names[SC235HGS_NUM_SUPPLIES] = {
	[SUP_DOVDD] = "dovdd",	/* Digital I/O power 1.8 V */
	[SUP_DVDD]  = "dvdd",	/* Digital core power 1.2 V */
	[SUP_AVDD]  = "avdd",	/* Analog power 3.0 V（腕部 R1 首件是 2.8 V） */
};

struct regval {
	u16 addr;
	u8 val;
};

struct sc235hgs_mode {
	u32 bus_fmt;
	u32 width;
	u32 height;
	u32 hts_def;
	u32 vts_def;
	u32 exp_def;
	const struct regval *reg_list;
	u32 hdr_mode;
	u32 xvclk_freq;
	u32 link_freq_idx;
	u32 vc[PAD_MAX];
};

struct sc235hgs {
	struct i2c_client	*client;
	struct clk		*xvclk;
	struct gpio_desc	*reset_gpio;
	struct regulator_bulk_data supplies[SC235HGS_NUM_SUPPLIES];


	struct v4l2_subdev	subdev;
	struct media_pad	pad;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl	*exposure;
	struct v4l2_ctrl	*anal_gain;
	struct v4l2_ctrl	*hblank;
	struct v4l2_ctrl	*vblank;
	struct v4l2_ctrl	*pixel_rate;
	struct v4l2_ctrl	*link_freq;
	struct v4l2_ctrl	*test_pattern;
	struct mutex		mutex;
	bool			streaming;
	bool			power_on;
	const struct sc235hgs_mode *cur_mode;
	u32			module_index;
	const char		*module_facing;
	const char		*module_name;
	const char		*len_name;
	int			active_trigger;
};

#define to_sc235hgs(sd) container_of(sd, struct sc235hgs, subdev)

/* XT01 0x6d, standby until V4L2 controls and trigger settings are applied. */
static const struct regval sc235hgs_linear_10_1600x1200_regs[] = {
	{0x2103, 0x01},
	{REG_DELAY, 10},
	{0x2100, 0x00},
	{0x36e9, 0x80},
	{0x37f9, 0x80},
	{0x300c, 0x08},
	{0x3018, 0x3a},
	{0x3019, 0x0c},
	{0x301f, 0x6d},
	{0x3037, 0x00},
	{0x3043, 0x10},
	{0x3058, 0x10},
	{0x3059, 0x32},
	{0x305a, 0x44},
	{0x3062, 0x00},
	{0x3200, 0x00},
	{0x3201, 0x00},
	{0x3202, 0x00},
	{0x3203, 0x00},
	{0x3204, 0x06},
	{0x3205, 0x4f},
	{0x3206, 0x04},
	{0x3207, 0xbf},
	{0x3208, 0x06},
	{0x3209, 0x40},
	{0x320a, 0x04},
	{0x320b, 0xb0},
	{0x320c, SC235HGS_HTS >> 8},
	{0x320d, SC235HGS_HTS & 0xff},
	{0x320e, 0x05},
	{0x320f, 0xdc},
	{0x3210, 0x00},
	{0x3211, 0x08},
	{0x3212, 0x00},
	{0x3213, 0x08},
	{0x321f, 0x0b},
	{0x322f, 0x00},
	{0x3231, 0x00},
	{0x3250, 0x03},
	{0x3253, 0x22},
	{0x325f, 0x24},
	{0x3271, 0x12},
	{0x3273, 0x13},
	{0x32c0, 0x07},
	{0x32d1, 0x23},
	{0x3300, 0x04},
	{0x3301, 0x10},
	{0x3302, 0x00},
	{0x3303, 0x30},
	{0x3304, 0x68},
	{0x3305, 0x00},
	{0x3306, 0x58},
	{0x3307, 0x08},
	{0x3309, 0x88},
	{0x330a, 0x00},
	{0x330b, 0xf0},
	{0x330c, 0x0c},
	{0x330d, 0x18},
	{0x330e, 0x08},
	{0x330f, 0x04},
	{0x3311, 0x03},
	{0x3314, 0xfb},
	{0x3315, 0x10},
	{0x3316, 0xa8},
	{0x3317, 0xaa},
	{0x331f, 0x42},
	{0x3320, 0xf1},
	{0x3328, 0xf0},
	{0x3329, 0x35},
	{0x332a, 0x20},
	{0x332b, 0x00},
	{0x332c, 0x18},
	{0x332d, 0x00},
	{0x332e, 0x3d},
	{0x332f, 0x78},
	{0x3335, 0x00},
	{0x3336, 0x98},
	{0x3338, 0x00},
	{0x3339, 0x08},
	{0x333c, 0x00},
	{0x333d, 0x04},
	{0x3341, 0x1e},
	{0x3342, 0x00},
	{0x3343, 0x06},
	{0x3344, 0x88},
	{0x3345, 0x18},
	{0x3366, 0x04},
	{0x3385, 0x59},
	{0x3387, 0x79},
	{0x33b1, 0x08},
	{0x33ef, 0x04},
	{0x33f6, 0x00},
	{0x33f7, 0x00},
	{0x33f8, 0x01},
	{0x33f9, 0x00},
	{0x33fa, 0x00},
	{0x33fc, 0x00},
	{0x33fd, 0x00},
	{0x33fe, 0x00},
	{0x3407, 0x1b},
	{0x340e, 0x04},
	{0x340f, 0x05},
	{0x3410, 0x00},
	{0x3414, 0x02},
	{0x3415, 0xd9},
	{0x3417, 0x20},
	{0x3419, 0x18},
	{0x341a, 0x02},
	{0x341b, 0xe1},
	{0x3435, 0x07},
	{0x3436, 0x02},
	{0x3437, 0x16},
	{0x3438, 0x01},
	{0x3439, 0xb1},
	{0x343a, 0x01},
	{0x343b, 0x6e},
	{0x343c, 0x01},
	{0x343d, 0x6e},
	{0x344e, 0x07},
	{0x349e, 0x0b},
	{0x34af, 0x02},
	{0x34f3, 0x80},
	{0x34f4, 0x88},
	{0x34f5, 0xb8},
	{0x3619, 0x20},
	{0x361a, 0x9a},
	{0x3630, 0x88},
	{0x3633, 0x44},
	{0x3634, 0x04},
	{0x3636, 0x0f},
	{0x3637, 0x49},
	{0x3639, 0x4e},
	{0x363a, 0x80},
	{0x363b, 0x05},
	{0x363c, 0x0f},
	{0x363d, 0x0e},
	{0x363e, 0xe0},
	{0x363f, 0x05},
	{0x3648, 0x4b},
	{0x364a, 0x24},
	{0x3654, 0x40},
	{0x3660, 0x82},
	{0x3661, 0x86},
	{0x3662, 0x86},
	{0x3663, 0x8b},
	{0x3664, 0xa6},
	{0x3665, 0x80},
	{0x3666, 0x88},
	{0x3667, 0x98},
	{0x3668, 0xb8},
	{0x3670, 0x00},
	{0x3671, 0x04},
	{0x3672, 0xca},
	{0x367c, 0x53},
	{0x367d, 0x53},
	{0x367e, 0x54},
	{0x3680, 0x04},
	{0x3681, 0x04},
	{0x3682, 0x06},
	{0x3684, 0x8f},
	{0x3685, 0x8f},
	{0x3686, 0x0f},
	{0x36c0, 0x02},
	{0x36c1, 0x88},
	{0x36c6, 0x08},
	{0x36c7, 0x88},
	{0x36c8, 0x80},
	{0x36c9, 0x98},
	{0x36ca, 0x80},
	{0x36cb, 0x88},
	{0x36ea, 0x0c},
	{0x36eb, 0x0c},
	{0x36ec, 0x43},
	{0x36ed, 0x08},
	{0x3718, 0x04},
	{0x3719, 0x06},
	{0x3722, 0x08},
	{0x3724, 0xc1},
	{0x3729, 0x00},
	{0x372a, 0x00},
	{0x3778, 0xc8},
	{0x3779, 0xd8},
	{0x377a, 0xd8},
	{0x3794, 0x02},
	{0x3795, 0x02},
	{0x3796, 0x02},
	{0x3798, 0x0a},
	{0x3799, 0x02},
	{0x379a, 0x02},
	{0x37c4, 0x08},
	{0x37c5, 0x88},
	{0x37d2, 0x80},
	{0x37d3, 0x88},
	{0x37d4, 0x80},
	{0x37d5, 0x88},
	{0x37fa, 0x09},
	{0x37fb, 0xa2},
	{0x37fc, 0x00},
	{0x37fd, 0x0a},
	{0x3900, 0x1d},
	{0x3903, 0x40},
	{0x3904, 0x0e},
	{0x3905, 0x4d},
	{0x391f, 0x41},
	{0x3933, 0x80},
	{0x3934, 0x0e},
	{0x3937, 0x7d},
	{0x39c1, 0x6c},
	{0x3a80, 0xa0},
	{0x3c0a, 0x2a},
	{0x3e00, 0x00},
	{0x3e01, 0x5d},
	{0x3e02, 0x60},
	{0x3e03, 0x0b},
	{0x3e08, 0x00},
	{0x3e09, 0x20},
	{0x4321, 0x10},
	{0x4330, 0x50},
	{0x4331, 0x20},
	{0x4360, 0x07},
	{0x4362, 0xf0},
	{0x4364, 0xf0},
	{0x4365, 0x18},
	{0x4366, 0x38},
	{0x4368, 0x78},
	{0x436a, 0x88},
	{0x436b, 0x18},
	{0x436c, 0x38},
	{0x4370, 0x00},
	{0x4371, 0x00},
	{0x4372, 0x18},
	{0x4373, 0x38},
	{0x4424, 0x02},
	{0x4837, 0x13},
	{0x5000, 0x3e},
	{0x5011, 0x00},
	{0x5016, 0x02},
	{0x5019, 0xcb},
	{0x501b, 0x6d},
	{0x502e, 0x21},
	{0x5104, 0x0c},
	{0x5105, 0x0a},
	{0x510d, 0x33},
	{0x550f, 0x58},
	{0x36e9, 0x03},
	{0x37f9, 0x03},
	{REG_NULL, 0x00},
};

static const struct sc235hgs_mode supported_modes[] = {
	{
		.width = 1600,
		.height = 1200,
		.exp_def = SC235HGS_VTS_MIN - SC235HGS_EXPOSURE_MARGIN,
		.hts_def = SC235HGS_LINE_PIXELS,
		.vts_def = SC235HGS_LINE_RATE / 20,
		.bus_fmt = MEDIA_BUS_FMT_SBGGR10_1X10,
		.reg_list = sc235hgs_linear_10_1600x1200_regs,
		.hdr_mode = NO_HDR,
		.xvclk_freq = 24000000,
		.link_freq_idx = 0,
		.vc[PAD0] = V4L2_MBUS_CSI2_CHANNEL_0,
	},
};

static const u32 sc235hgs_fps[] = { 20, 30, 60 };

static const s64 link_freq_menu_items[] = {
	SC235HGS_LINK_FREQ,
};

static const char * const sc235hgs_test_pattern_menu[] = {
	"Disabled",
	"Vertical Color Bar Type 1",
};

/* Write registers up to 4 at a time */
static int sc235hgs_write_reg(struct i2c_client *client, u16 reg,
			      u32 len, u32 val)
{
	u32 buf_i, val_i;
	u8 buf[6];
	u8 *val_p;
	__be32 val_be;

	if (len > 4)
		return -EINVAL;

	buf[0] = reg >> 8;
	buf[1] = reg & 0xff;

	val_be = cpu_to_be32(val);
	val_p = (u8 *)&val_be;
	buf_i = 2;
	val_i = 4 - len;

	while (val_i < 4)
		buf[buf_i++] = val_p[val_i++];

	if (i2c_master_send(client, buf, len + 2) != len + 2)
		return -EIO;
	return 0;
}

static int sc235hgs_write_array(struct i2c_client *client,
				const struct regval *regs)
{
	u32 i;
	int ret = 0;

	for (i = 0; ret == 0 && regs[i].addr != REG_NULL; i++) {
		if (regs[i].addr == REG_DELAY) {
			usleep_range(regs[i].val * 1000, regs[i].val * 1000 + 1000);
			continue;
		}
		ret = sc235hgs_write_reg(client, regs[i].addr,
					 SC235HGS_REG_VALUE_08BIT, regs[i].val);
	}

	return ret;
}

/* Read registers up to 4 at a time */
static int sc235hgs_read_reg(struct i2c_client *client, u16 reg,
			     unsigned int len, u32 *val)
{
	struct i2c_msg msgs[2];
	u8 *data_be_p;
	__be32 data_be = 0;
	__be16 reg_addr_be = cpu_to_be16(reg);
	int ret;

	if (len > 4 || !len)
		return -EINVAL;

	data_be_p = (u8 *)&data_be;
	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = 2;
	msgs[0].buf = (u8 *)&reg_addr_be;

	msgs[1].addr = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = len;
	msgs[1].buf = &data_be_p[4 - len];

	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret != ARRAY_SIZE(msgs))
		return ret < 0 ? ret : -EIO;

	*val = be32_to_cpu(data_be);

	return 0;
}

/*
 * 手册表 2-8（0x3e03[3]=1）：粗档 0x3e08 每档的起点倍数，细档 0x3e09 取 0x20～0x3f，
 * 该档增益 = 起点 × 细档 / 0x20。0x80 起打开 DCG。
 */
static const struct {
	u32 base;	/* 起点倍数 ×1000 */
	u8 coarse;
} sc235hgs_again_steps[] = {
	{ 1000, 0x00 },
	{ 2000, 0x01 },
	{ 2300, 0x80 },
	{ 4600, 0x81 },
	{ 9200, 0x83 },
	{ 18400, 0x87 },
};

#define SC235HGS_AGAIN_MAX_X1000	36225	/* 0x87/0x3f */

static int sc235hgs_set_gain_reg(struct sc235hgs *sc235hgs, u32 gain)
{
	u32 gain_x1000 = gain * 1000 / 32;
	u32 again, coarse = 0x00, fine = 0x20, dfine = 0x80;
	int i, ret;

	if (gain_x1000 < 1000)
		gain_x1000 = 1000;

	again = min_t(u32, gain_x1000, SC235HGS_AGAIN_MAX_X1000);
	for (i = ARRAY_SIZE(sc235hgs_again_steps) - 1; i >= 0; i--) {
		if (again >= sc235hgs_again_steps[i].base) {
			coarse = sc235hgs_again_steps[i].coarse;
			fine = again * 32 / sc235hgs_again_steps[i].base;
			again = sc235hgs_again_steps[i].base * fine / 32;
			break;
		}
	}
	fine = clamp_t(u32, fine, 0x20, 0x3f);

	/* 模拟增益到顶后用数字细档补，最多 2 倍（0x3e06=0，0x3e07 0x80～0xfc） */
	if (gain_x1000 > again)
		dfine = clamp_t(u32, gain_x1000 * 128 / again, 0x80, 0xfc);

	dev_dbg(&sc235hgs->client->dev,
		"gain 0x%x: again 0x%02x/0x%02x, dgain 0x00/0x%02x\n",
		gain, coarse, fine, dfine);

	ret = sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_ANA_GAIN,
				 SC235HGS_REG_VALUE_08BIT, coarse);
	ret |= sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_ANA_FINE_GAIN,
				  SC235HGS_REG_VALUE_08BIT, fine);
	ret |= sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_DIG_GAIN,
				  SC235HGS_REG_VALUE_08BIT, 0x00);
	ret |= sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_DIG_FINE_GAIN,
				  SC235HGS_REG_VALUE_08BIT, dfine);
	return ret;
}

static int sc235hgs_get_reso_dist(const struct sc235hgs_mode *mode,
				  struct v4l2_mbus_framefmt *framefmt)
{
	return abs(mode->width - framefmt->width) +
	       abs(mode->height - framefmt->height);
}

static const struct sc235hgs_mode *
sc235hgs_find_best_fit(struct v4l2_subdev_format *fmt)
{
	struct v4l2_mbus_framefmt *framefmt = &fmt->format;
	int dist;
	int cur_best_fit = 0;
	int cur_best_fit_dist = -1;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(supported_modes); i++) {
		dist = sc235hgs_get_reso_dist(&supported_modes[i], framefmt);
		if (cur_best_fit_dist == -1 || dist < cur_best_fit_dist) {
			cur_best_fit_dist = dist;
			cur_best_fit = i;
		}
	}

	return &supported_modes[cur_best_fit];
}

static int sc235hgs_set_fmt(struct v4l2_subdev *sd,
			    struct v4l2_subdev_pad_config *cfg,
			    struct v4l2_subdev_format *fmt)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	const struct sc235hgs_mode *mode;
	s64 h_blank, vblank_def;

	mutex_lock(&sc235hgs->mutex);

	mode = sc235hgs_find_best_fit(fmt);
	fmt->format.code = mode->bus_fmt;
	fmt->format.width = mode->width;
	fmt->format.height = mode->height;
	fmt->format.field = V4L2_FIELD_NONE;
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
		*v4l2_subdev_get_try_format(sd, cfg, fmt->pad) = fmt->format;
#else
		mutex_unlock(&sc235hgs->mutex);
		return -ENOTTY;
#endif
	} else {
		sc235hgs->cur_mode = mode;
		h_blank = mode->hts_def - mode->width;
		__v4l2_ctrl_modify_range(sc235hgs->hblank, h_blank,
					 h_blank, 1, h_blank);
		vblank_def = mode->vts_def - mode->height;
		__v4l2_ctrl_modify_range(sc235hgs->vblank,
					 SC235HGS_VTS_MIN - mode->height,
					 SC235HGS_VTS_MAX - mode->height,
					 1, vblank_def);
		__v4l2_ctrl_s_ctrl_int64(sc235hgs->pixel_rate,
					 SC235HGS_PIXEL_RATE);
		__v4l2_ctrl_s_ctrl(sc235hgs->link_freq, mode->link_freq_idx);
	}

	mutex_unlock(&sc235hgs->mutex);

	return 0;
}

static int sc235hgs_get_fmt(struct v4l2_subdev *sd,
			    struct v4l2_subdev_pad_config *cfg,
			    struct v4l2_subdev_format *fmt)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	const struct sc235hgs_mode *mode = sc235hgs->cur_mode;

	mutex_lock(&sc235hgs->mutex);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
		fmt->format = *v4l2_subdev_get_try_format(sd, cfg, fmt->pad);
#else
		mutex_unlock(&sc235hgs->mutex);
		return -ENOTTY;
#endif
	} else {
		fmt->format.width = mode->width;
		fmt->format.height = mode->height;
		fmt->format.code = mode->bus_fmt;
		fmt->format.field = V4L2_FIELD_NONE;
		fmt->reserved[0] = mode->vc[PAD0];
	}
	mutex_unlock(&sc235hgs->mutex);

	return 0;
}

static int sc235hgs_enum_mbus_code(struct v4l2_subdev *sd,
				   struct v4l2_subdev_pad_config *cfg,
				   struct v4l2_subdev_mbus_code_enum *code)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);

	if (code->index != 0)
		return -EINVAL;
	code->code = sc235hgs->cur_mode->bus_fmt;

	return 0;
}

static int sc235hgs_enum_frame_sizes(struct v4l2_subdev *sd,
				     struct v4l2_subdev_pad_config *cfg,
				     struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(supported_modes))
		return -EINVAL;

	if (fse->code != supported_modes[0].bus_fmt)
		return -EINVAL;

	fse->min_width  = supported_modes[fse->index].width;
	fse->max_width  = supported_modes[fse->index].width;
	fse->max_height = supported_modes[fse->index].height;
	fse->min_height = supported_modes[fse->index].height;

	return 0;
}

static int sc235hgs_enable_test_pattern(struct sc235hgs *sc235hgs, u32 pattern)
{
	u32 val = 0;
	int ret;

	ret = sc235hgs_read_reg(sc235hgs->client, SC235HGS_REG_TEST_PATTERN,
				SC235HGS_REG_VALUE_08BIT, &val);
	if (ret)
		return ret;
	if (pattern)
		val |= SC235HGS_TEST_PATTERN_BIT_MASK;
	else
		val &= ~SC235HGS_TEST_PATTERN_BIT_MASK;

	ret |= sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_TEST_PATTERN,
				  SC235HGS_REG_VALUE_08BIT, val);
	return ret;
}

static int sc235hgs_g_frame_interval(struct v4l2_subdev *sd,
				     struct v4l2_subdev_frame_interval *fi)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	u32 vts, divisor;

	mutex_lock(&sc235hgs->mutex);
	vts = sc235hgs->cur_mode->height + sc235hgs->vblank->val;
	divisor = gcd(vts, SC235HGS_LINE_RATE);
	fi->interval.numerator = vts / divisor;
	fi->interval.denominator = SC235HGS_LINE_RATE / divisor;
	mutex_unlock(&sc235hgs->mutex);

	return 0;
}

static int sc235hgs_s_frame_interval(struct v4l2_subdev *sd,
				     struct v4l2_subdev_frame_interval *fi)
{
	struct sc235hgs *sensor = to_sc235hgs(sd);
	unsigned int i;
	int ret = -EINVAL;

	if (!fi->interval.numerator)
		return -EINVAL;

	mutex_lock(&sensor->mutex);
	if (sensor->streaming ? sensor->active_trigger : trigger_mode) {
		ret = -EBUSY;
		goto out;
	}
	for (i = 0; i < ARRAY_SIZE(sc235hgs_fps); i++) {
		u32 fps = sc235hgs_fps[i];

		if ((u64)fi->interval.numerator * fps != fi->interval.denominator)
			continue;

		ret = __v4l2_ctrl_s_ctrl(sensor->vblank,
					 SC235HGS_LINE_RATE / fps - sensor->cur_mode->height);
		if (!ret) {
			fi->interval.numerator = 1;
			fi->interval.denominator = fps;
		}
		break;
	}
out:
	mutex_unlock(&sensor->mutex);
	return ret;
}

static int sc235hgs_g_mbus_config(struct v4l2_subdev *sd,
				  unsigned int pad_id,
				  struct v4l2_mbus_config *config)
{
	config->type = V4L2_MBUS_CSI2_DPHY;
	config->flags = 1 << (SC235HGS_LANES - 1) |
			V4L2_MBUS_CSI2_CHANNEL_0 |
			V4L2_MBUS_CSI2_CONTINUOUS_CLOCK;

	return 0;
}

static void sc235hgs_get_module_inf(struct sc235hgs *sc235hgs,
				    struct rkmodule_inf *inf)
{
	memset(inf, 0, sizeof(*inf));
	strscpy(inf->base.sensor, SC235HGS_NAME, sizeof(inf->base.sensor));
	strscpy(inf->base.module, sc235hgs->module_name,
		sizeof(inf->base.module));
	strscpy(inf->base.lens, sc235hgs->len_name, sizeof(inf->base.lens));
}

static long sc235hgs_ioctl(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	struct rkmodule_hdr_cfg *hdr;
	long ret = 0;
	u32 stream = 0;

	switch (cmd) {
	case RKMODULE_GET_MODULE_INFO:
		sc235hgs_get_module_inf(sc235hgs, (struct rkmodule_inf *)arg);
		break;
	case RKMODULE_GET_HDR_CFG:
		hdr = (struct rkmodule_hdr_cfg *)arg;
		hdr->esp.mode = HDR_NORMAL_VC;
		hdr->hdr_mode = sc235hgs->cur_mode->hdr_mode;
		break;
	case RKMODULE_SET_HDR_CFG:
		hdr = (struct rkmodule_hdr_cfg *)arg;
		if (hdr->hdr_mode != NO_HDR) {
			dev_err(&sc235hgs->client->dev,
				"only linear mode supported, hdr mode %d\n",
				hdr->hdr_mode);
			ret = -EINVAL;
		}
		break;
	case PREISP_CMD_SET_HDRAE_EXP:
		break;
	case RKMODULE_SET_QUICK_STREAM:
		stream = *((u32 *)arg);
		ret = sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_CTRL_MODE,
					 SC235HGS_REG_VALUE_08BIT,
					 stream ? SC235HGS_MODE_STREAMING :
						  SC235HGS_MODE_SW_STANDBY);
		break;
	default:
		ret = -ENOIOCTLCMD;
		break;
	}

	return ret;
}

#ifdef CONFIG_COMPAT
static long sc235hgs_compat_ioctl32(struct v4l2_subdev *sd,
				    unsigned int cmd, unsigned long arg)
{
	void __user *up = compat_ptr(arg);
	struct rkmodule_inf *inf;
	struct rkmodule_hdr_cfg *hdr;
	long ret;
	u32 stream = 0;

	switch (cmd) {
	case RKMODULE_GET_MODULE_INFO:
		inf = kzalloc(sizeof(*inf), GFP_KERNEL);
		if (!inf)
			return -ENOMEM;
		ret = sc235hgs_ioctl(sd, cmd, inf);
		if (!ret && copy_to_user(up, inf, sizeof(*inf)))
			ret = -EFAULT;
		kfree(inf);
		break;
	case RKMODULE_GET_HDR_CFG:
		hdr = kzalloc(sizeof(*hdr), GFP_KERNEL);
		if (!hdr)
			return -ENOMEM;
		ret = sc235hgs_ioctl(sd, cmd, hdr);
		if (!ret && copy_to_user(up, hdr, sizeof(*hdr)))
			ret = -EFAULT;
		kfree(hdr);
		break;
	case RKMODULE_SET_HDR_CFG:
		hdr = kzalloc(sizeof(*hdr), GFP_KERNEL);
		if (!hdr)
			return -ENOMEM;
		if (copy_from_user(hdr, up, sizeof(*hdr)))
			ret = -EFAULT;
		else
			ret = sc235hgs_ioctl(sd, cmd, hdr);
		kfree(hdr);
		break;
	case PREISP_CMD_SET_HDRAE_EXP:
		ret = 0;
		break;
	case RKMODULE_SET_QUICK_STREAM:
		if (copy_from_user(&stream, up, sizeof(u32)))
			ret = -EFAULT;
		else
			ret = sc235hgs_ioctl(sd, cmd, &stream);
		break;
	default:
		ret = -ENOIOCTLCMD;
		break;
	}

	return ret;
}
#endif

static int sc235hgs_update_bits(struct i2c_client *client, u16 reg, u8 mask, u8 val)
{
	u32 v;
	int ret = sc235hgs_read_reg(client, reg, SC235HGS_REG_VALUE_08BIT, &v);

	if (ret)
		return ret;
	return sc235hgs_write_reg(client, reg, SC235HGS_REG_VALUE_08BIT, (v & ~mask) | (val & mask));
}

/* 在表和控件都写完、开流之前调用；寄存器含义见文件头 trigger_mode 的说明 */
static int sc235hgs_apply_trigger(struct sc235hgs *sc235hgs)
{
	struct i2c_client *client = sc235hgs->client;
	int ret = 0;

	switch (sc235hgs->active_trigger) {
	case 0:
		return 0;
	case 1:
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_TRIG_RB_H,
					  SC235HGS_REG_VALUE_08BIT, (trigger_rb >> 8) & 0xff);
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_TRIG_RB_L,
					  SC235HGS_REG_VALUE_08BIT, trigger_rb & 0xff);
		ret |= sc235hgs_update_bits(client, SC235HGS_REG_TRIG_EN, BIT(0), BIT(0));
		break;
	case 2:
		ret |= sc235hgs_update_bits(client, SC235HGS_REG_TRIG_CTRL,
					    BIT(7) | BIT(3), BIT(3));
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_VTS_H, SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_VTS_TRIGGER_SINGLE >> 8);
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_VTS_L, SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_VTS_TRIGGER_SINGLE & 0xff);
		ret |= sc235hgs_update_bits(client, SC235HGS_REG_EXP_IMMEDIATE, BIT(4), BIT(4));
		ret |= sc235hgs_update_bits(client, SC235HGS_REG_TRIG_SINGLE, BIT(2), BIT(2));
		break;
	case 3:
		ret |= sc235hgs_update_bits(client, SC235HGS_REG_SLAVE, BIT(3), BIT(3));
		break;
	default:
		dev_warn(&client->dev, "unknown trigger_mode %d, free run\n",
			 sc235hgs->active_trigger);
		return 0;
	}
	dev_info(&client->dev, "trigger mode %d (rb %d), ret %d\n",
		 sc235hgs->active_trigger, trigger_rb, ret);
	return ret;
}

static int __sc235hgs_start_stream(struct sc235hgs *sc235hgs)
{
	int ret;

	ret = sc235hgs_write_array(sc235hgs->client, sc235hgs->cur_mode->reg_list);
	if (ret)
		return ret;
	sc235hgs->active_trigger = trigger_mode;
	/* In case these controls are set before streaming */
	ret = __v4l2_ctrl_handler_setup(&sc235hgs->ctrl_handler);
	if (ret)
		return ret;
	ret = sc235hgs_apply_trigger(sc235hgs);
	if (ret)
		return ret;

	return sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_CTRL_MODE,
				  SC235HGS_REG_VALUE_08BIT,
				  SC235HGS_MODE_STREAMING);
}

static int __sc235hgs_stop_stream(struct sc235hgs *sc235hgs)
{
	return sc235hgs_write_reg(sc235hgs->client, SC235HGS_REG_CTRL_MODE,
				  SC235HGS_REG_VALUE_08BIT,
				  SC235HGS_MODE_SW_STANDBY);
}

static int sc235hgs_s_stream(struct v4l2_subdev *sd, int on)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	struct i2c_client *client = sc235hgs->client;
	int ret = 0;

	mutex_lock(&sc235hgs->mutex);
	on = !!on;
	if (on == sc235hgs->streaming)
		goto unlock_and_return;
	if (on) {
		ret = pm_runtime_get_sync(&client->dev);
		if (ret < 0) {
			pm_runtime_put_noidle(&client->dev);
			goto unlock_and_return;
		}
		ret = __sc235hgs_start_stream(sc235hgs);
		if (ret) {
			v4l2_err(sd, "start stream failed while write regs\n");
			pm_runtime_put(&client->dev);
			goto unlock_and_return;
		}
	} else {
		ret = __sc235hgs_stop_stream(sc235hgs);
		pm_runtime_put(&client->dev);
	}

	sc235hgs->streaming = on;
unlock_and_return:
	mutex_unlock(&sc235hgs->mutex);
	return ret;
}

static int sc235hgs_s_power(struct v4l2_subdev *sd, int on)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	struct i2c_client *client = sc235hgs->client;
	int ret = 0;

	mutex_lock(&sc235hgs->mutex);

	if (sc235hgs->power_on == !!on)
		goto unlock_and_return;

	if (on) {
		ret = pm_runtime_get_sync(&client->dev);
		if (ret < 0) {
			pm_runtime_put_noidle(&client->dev);
			goto unlock_and_return;
		}
		ret = 0;
		sc235hgs->power_on = true;
	} else {
		pm_runtime_put(&client->dev);
		sc235hgs->power_on = false;
	}

unlock_and_return:
	mutex_unlock(&sc235hgs->mutex);

	return ret;
}

/* J5 shares DOVDD with the MCU's IMU. Never drive MCLK into an unpowered module. */
static int __sc235hgs_power_on(struct sc235hgs *sensor)
{
	struct device *dev = &sensor->client->dev;
	unsigned long rate = sensor->cur_mode->xvclk_freq;
	int ret, i;

	gpiod_set_value_cansleep(sensor->reset_gpio, 1);
	ret = clk_set_rate(sensor->xvclk, rate);
	if (ret)
		return ret;
	if (clk_get_rate(sensor->xvclk) != rate)
		return -EINVAL;

	/* SC235HGS V1.0 Fig. 1-5: DOVDD, DVDD, AVDD, release XSHUTDN. */
	for (i = 0; i < SC235HGS_NUM_SUPPLIES; i++) {
		ret = regulator_enable(sensor->supplies[i].consumer);
		if (ret) {
			dev_err(dev, "cannot enable %s: %d\n",
				sensor->supplies[i].supply, ret);
			goto disable_supplies;
		}
		usleep_range(1000, 1500);
	}
	ret = clk_prepare_enable(sensor->xvclk);
	if (ret)
		goto disable_supplies;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(sensor->reset_gpio, 0);
	usleep_range(6000, 8000);
	return 0;

disable_supplies:
	while (--i >= 0)
		regulator_disable(sensor->supplies[i].consumer);
	return ret;
}

static void __sc235hgs_power_off(struct sc235hgs *sensor)
{
	int i;

	gpiod_set_value_cansleep(sensor->reset_gpio, 1);
	usleep_range(500, 1000);
	clk_disable_unprepare(sensor->xvclk);
	for (i = SC235HGS_NUM_SUPPLIES - 1; i >= 0; i--) {
		regulator_disable(sensor->supplies[i].consumer);
		usleep_range(1000, 1500);
	}
}

static int sc235hgs_runtime_resume(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);

	return __sc235hgs_power_on(to_sc235hgs(sd));
}

static int sc235hgs_runtime_suspend(struct device *dev)
{
	struct i2c_client *client = to_i2c_client(dev);
	struct v4l2_subdev *sd = i2c_get_clientdata(client);

	__sc235hgs_power_off(to_sc235hgs(sd));

	return 0;
}

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
static int sc235hgs_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);
	struct v4l2_mbus_framefmt *try_fmt =
				v4l2_subdev_get_try_format(sd, fh->pad, 0);
	const struct sc235hgs_mode *def_mode = &supported_modes[0];

	mutex_lock(&sc235hgs->mutex);
	try_fmt->width = def_mode->width;
	try_fmt->height = def_mode->height;
	try_fmt->code = def_mode->bus_fmt;
	try_fmt->field = V4L2_FIELD_NONE;
	mutex_unlock(&sc235hgs->mutex);

	return 0;
}
#endif

static int sc235hgs_enum_frame_interval(struct v4l2_subdev *sd,
					struct v4l2_subdev_pad_config *cfg,
					struct v4l2_subdev_frame_interval_enum *fie)
{
	const struct sc235hgs_mode *mode = &supported_modes[0];

	if (fie->index >= ARRAY_SIZE(sc235hgs_fps))
		return -EINVAL;

	fie->code = mode->bus_fmt;
	fie->width = mode->width;
	fie->height = mode->height;
	fie->interval.numerator = 1;
	fie->interval.denominator = sc235hgs_fps[fie->index];
	fie->reserved[0] = mode->hdr_mode;
	return 0;
}

static const struct dev_pm_ops sc235hgs_pm_ops = {
	SET_RUNTIME_PM_OPS(sc235hgs_runtime_suspend,
			   sc235hgs_runtime_resume, NULL)
};

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
static const struct v4l2_subdev_internal_ops sc235hgs_internal_ops = {
	.open = sc235hgs_open,
};
#endif

static const struct v4l2_subdev_core_ops sc235hgs_core_ops = {
	.s_power = sc235hgs_s_power,
	.ioctl = sc235hgs_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl32 = sc235hgs_compat_ioctl32,
#endif
};

static const struct v4l2_subdev_video_ops sc235hgs_video_ops = {
	.s_stream = sc235hgs_s_stream,
	.g_frame_interval = sc235hgs_g_frame_interval,
	.s_frame_interval = sc235hgs_s_frame_interval,
};

static const struct v4l2_subdev_pad_ops sc235hgs_pad_ops = {
	.enum_mbus_code = sc235hgs_enum_mbus_code,
	.enum_frame_size = sc235hgs_enum_frame_sizes,
	.enum_frame_interval = sc235hgs_enum_frame_interval,
	.get_fmt = sc235hgs_get_fmt,
	.set_fmt = sc235hgs_set_fmt,
	.get_mbus_config = sc235hgs_g_mbus_config,
};

static const struct v4l2_subdev_ops sc235hgs_subdev_ops = {
	.core	= &sc235hgs_core_ops,
	.video	= &sc235hgs_video_ops,
	.pad	= &sc235hgs_pad_ops,
};

static int sc235hgs_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sc235hgs *sc235hgs = container_of(ctrl->handler,
						 struct sc235hgs, ctrl_handler);
	struct i2c_client *client = sc235hgs->client;
	s64 max;
	int ret = 0;
	u32 val = 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		/* Update max exposure while meeting expected vblanking */
		max = sc235hgs->cur_mode->height + ctrl->val -
		      SC235HGS_EXPOSURE_MARGIN;
		if (sc235hgs->exposure->val > max) {
			ret = __v4l2_ctrl_s_ctrl(sc235hgs->exposure, max);
			if (ret)
				return ret;
		}
		ret = __v4l2_ctrl_modify_range(sc235hgs->exposure,
					       sc235hgs->exposure->minimum, max,
					       sc235hgs->exposure->step,
					       sc235hgs->exposure->default_value);
		if (ret)
			return ret;
		break;
	}

	if (!pm_runtime_get_if_in_use(&client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		val = ctrl->val;
		ret = sc235hgs_write_reg(client, SC235HGS_REG_EXPOSURE_H,
					 SC235HGS_REG_VALUE_08BIT,
					 SC235HGS_FETCH_EXP_H(val));
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_EXPOSURE_M,
					  SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_FETCH_EXP_M(val));
		ret |= sc235hgs_write_reg(client, SC235HGS_REG_EXPOSURE_L,
					  SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_FETCH_EXP_L(val));
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = sc235hgs_set_gain_reg(sc235hgs, ctrl->val);
		break;
	case V4L2_CID_VBLANK:
		val = ctrl->val + sc235hgs->cur_mode->height;
		/* Single-shot trigger owns VTS. Write both bytes in one transfer. */
		if (sc235hgs->active_trigger != 2)
			ret = sc235hgs_write_reg(client, SC235HGS_REG_VTS_H,
						  SC235HGS_REG_VALUE_16BIT, val);
		break;
	case V4L2_CID_TEST_PATTERN:
		ret = sc235hgs_enable_test_pattern(sc235hgs, ctrl->val);
		break;
	case V4L2_CID_HFLIP:
		ret = sc235hgs_read_reg(client, SC235HGS_FLIP_MIRROR_REG,
					SC235HGS_REG_VALUE_08BIT, &val);
		if (ret)
			break;
		ret = sc235hgs_write_reg(client, SC235HGS_FLIP_MIRROR_REG,
					  SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_FETCH_MIRROR(val, ctrl->val));
		break;
	case V4L2_CID_VFLIP:
		ret = sc235hgs_read_reg(client, SC235HGS_FLIP_MIRROR_REG,
					SC235HGS_REG_VALUE_08BIT, &val);
		if (ret)
			break;
		ret = sc235hgs_write_reg(client, SC235HGS_FLIP_MIRROR_REG,
					  SC235HGS_REG_VALUE_08BIT,
					  SC235HGS_FETCH_FLIP(val, ctrl->val));
		break;
	default:
		dev_warn(&client->dev, "%s Unhandled id:0x%x, val:0x%x\n",
			 __func__, ctrl->id, ctrl->val);
		break;
	}

	pm_runtime_put(&client->dev);

	return ret;
}

static const struct v4l2_ctrl_ops sc235hgs_ctrl_ops = {
	.s_ctrl = sc235hgs_set_ctrl,
};

static int sc235hgs_initialize_controls(struct sc235hgs *sc235hgs)
{
	const struct sc235hgs_mode *mode = sc235hgs->cur_mode;
	struct v4l2_ctrl_handler *handler = &sc235hgs->ctrl_handler;
	s64 exposure_max, vblank_def;
	u32 h_blank;
	int ret;

	ret = v4l2_ctrl_handler_init(handler, 9);
	if (ret)
		return ret;
	handler->lock = &sc235hgs->mutex;

	sc235hgs->link_freq = v4l2_ctrl_new_int_menu(handler, NULL,
			V4L2_CID_LINK_FREQ,
			ARRAY_SIZE(link_freq_menu_items) - 1, 0,
			link_freq_menu_items);
	if (sc235hgs->link_freq)
		sc235hgs->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	sc235hgs->pixel_rate = v4l2_ctrl_new_std(handler, NULL,
			V4L2_CID_PIXEL_RATE, 0, SC235HGS_PIXEL_RATE, 1,
			SC235HGS_PIXEL_RATE);

	h_blank = mode->hts_def - mode->width;
	sc235hgs->hblank = v4l2_ctrl_new_std(handler, NULL, V4L2_CID_HBLANK,
					     h_blank, h_blank, 1, h_blank);
	if (sc235hgs->hblank)
		sc235hgs->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	vblank_def = mode->vts_def - mode->height;
	sc235hgs->vblank = v4l2_ctrl_new_std(handler, &sc235hgs_ctrl_ops,
					     V4L2_CID_VBLANK,
					     SC235HGS_VTS_MIN - mode->height,
					     SC235HGS_VTS_MAX - mode->height,
					     1, vblank_def);
	exposure_max = mode->vts_def - SC235HGS_EXPOSURE_MARGIN;
	sc235hgs->exposure = v4l2_ctrl_new_std(handler, &sc235hgs_ctrl_ops,
					       V4L2_CID_EXPOSURE,
					       SC235HGS_EXPOSURE_MIN,
					       exposure_max,
					       SC235HGS_EXPOSURE_STEP,
					       mode->exp_def);
	sc235hgs->anal_gain = v4l2_ctrl_new_std(handler, &sc235hgs_ctrl_ops,
						V4L2_CID_ANALOGUE_GAIN,
						SC235HGS_GAIN_MIN,
						SC235HGS_GAIN_MAX,
						SC235HGS_GAIN_STEP,
						SC235HGS_GAIN_DEFAULT);
	sc235hgs->test_pattern = v4l2_ctrl_new_std_menu_items(handler,
					&sc235hgs_ctrl_ops,
					V4L2_CID_TEST_PATTERN,
					ARRAY_SIZE(sc235hgs_test_pattern_menu) - 1,
					0, 0, sc235hgs_test_pattern_menu);
	v4l2_ctrl_new_std(handler, &sc235hgs_ctrl_ops,
			  V4L2_CID_HFLIP, 0, 1, 1, 0);
	v4l2_ctrl_new_std(handler, &sc235hgs_ctrl_ops,
			  V4L2_CID_VFLIP, 0, 1, 1, 0);
	if (handler->error) {
		ret = handler->error;
		dev_err(&sc235hgs->client->dev,
			"Failed to init controls(%d)\n", ret);
		goto err_free_handler;
	}

	sc235hgs->subdev.ctrl_handler = handler;

	return 0;

err_free_handler:
	v4l2_ctrl_handler_free(handler);

	return ret;
}

static int sc235hgs_check_sensor_id(struct sc235hgs *sc235hgs,
				    struct i2c_client *client)
{
	struct device *dev = &sc235hgs->client->dev;
	u32 id = 0;
	int ret;

	ret = sc235hgs_read_reg(client, SC235HGS_REG_CHIP_ID,
				SC235HGS_REG_VALUE_16BIT, &id);
	if (ret)
		return dev_err_probe(dev, ret, "chip ID read failed\n");
	if (id != CHIP_ID) {
		dev_err(dev, "Unexpected sensor id(%06x), ret(%d)\n", id, ret);
		return -ENODEV;
	}

	dev_info(dev, "Detected SC235HGS (id %04x)\n", CHIP_ID);

	return 0;
}

static int sc235hgs_configure_regulators(struct sc235hgs *sc235hgs)
{
	unsigned int i;

	for (i = 0; i < SC235HGS_NUM_SUPPLIES; i++)
		sc235hgs->supplies[i].supply = sc235hgs_supply_names[i];

	return devm_regulator_bulk_get(&sc235hgs->client->dev,
				       SC235HGS_NUM_SUPPLIES,
				       sc235hgs->supplies);
}

static int sc235hgs_probe(struct i2c_client *client,
			  const struct i2c_device_id *id)
{
	struct device *dev = &client->dev;
	struct device_node *node = dev->of_node;
	struct sc235hgs *sc235hgs;
	struct v4l2_subdev *sd;
	char facing[2];
	int ret;

	dev_info(dev, "driver version: %02x.%02x.%02x",
		 DRIVER_VERSION >> 16,
		 (DRIVER_VERSION & 0xff00) >> 8,
		 DRIVER_VERSION & 0x00ff);

	sc235hgs = devm_kzalloc(dev, sizeof(*sc235hgs), GFP_KERNEL);
	if (!sc235hgs)
		return -ENOMEM;

	ret = of_property_read_u32(node, RKMODULE_CAMERA_MODULE_INDEX,
				   &sc235hgs->module_index);
	ret |= of_property_read_string(node, RKMODULE_CAMERA_MODULE_FACING,
				       &sc235hgs->module_facing);
	ret |= of_property_read_string(node, RKMODULE_CAMERA_MODULE_NAME,
				       &sc235hgs->module_name);
	ret |= of_property_read_string(node, RKMODULE_CAMERA_LENS_NAME,
				       &sc235hgs->len_name);
	if (ret) {
		dev_err(dev, "could not get module information!\n");
		return -EINVAL;
	}

	sc235hgs->client = client;
	sc235hgs->cur_mode = &supported_modes[0];

	sc235hgs->xvclk = devm_clk_get(dev, "xvclk");
	if (IS_ERR(sc235hgs->xvclk)) {
		return dev_err_probe(dev, PTR_ERR(sc235hgs->xvclk), "xvclk\n");
	}

	sc235hgs->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(sc235hgs->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(sc235hgs->reset_gpio), "reset GPIO\n");

	ret = sc235hgs_configure_regulators(sc235hgs);
	if (ret) {
		dev_err(dev, "Failed to get power regulators\n");
		return ret;
	}

	mutex_init(&sc235hgs->mutex);

	sd = &sc235hgs->subdev;
	v4l2_i2c_subdev_init(sd, client, &sc235hgs_subdev_ops);
	ret = sc235hgs_initialize_controls(sc235hgs);
	if (ret)
		goto err_destroy_mutex;

	ret = __sc235hgs_power_on(sc235hgs);
	if (ret)
		goto err_free_handler;

	ret = sc235hgs_check_sensor_id(sc235hgs, client);
	if (ret)
		goto err_power_off;

#ifdef CONFIG_VIDEO_V4L2_SUBDEV_API
	sd->internal_ops = &sc235hgs_internal_ops;
	sd->flags |= V4L2_SUBDEV_FL_HAS_DEVNODE |
		     V4L2_SUBDEV_FL_HAS_EVENTS;
#endif
#if defined(CONFIG_MEDIA_CONTROLLER)
	sc235hgs->pad.flags = MEDIA_PAD_FL_SOURCE;
	sd->entity.function = MEDIA_ENT_F_CAM_SENSOR;
	ret = media_entity_pads_init(&sd->entity, 1, &sc235hgs->pad);
	if (ret < 0)
		goto err_power_off;
#endif

	memset(facing, 0, sizeof(facing));
	if (strcmp(sc235hgs->module_facing, "back") == 0)
		facing[0] = 'b';
	else
		facing[0] = 'f';

	snprintf(sd->name, sizeof(sd->name), "m%02d_%s_%s %s",
		 sc235hgs->module_index, facing,
		 SC235HGS_NAME, dev_name(sd->dev));
	ret = v4l2_async_register_subdev_sensor_common(sd);
	if (ret) {
		dev_err(dev, "v4l2 async register subdev failed\n");
		goto err_clean_entity;
	}

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	return 0;

err_clean_entity:
#if defined(CONFIG_MEDIA_CONTROLLER)
	media_entity_cleanup(&sd->entity);
#endif
err_power_off:
	__sc235hgs_power_off(sc235hgs);
err_free_handler:
	v4l2_ctrl_handler_free(&sc235hgs->ctrl_handler);
err_destroy_mutex:
	mutex_destroy(&sc235hgs->mutex);

	return ret;
}

static int sc235hgs_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct sc235hgs *sc235hgs = to_sc235hgs(sd);

	v4l2_async_unregister_subdev(sd);
#if defined(CONFIG_MEDIA_CONTROLLER)
	media_entity_cleanup(&sd->entity);
#endif
	v4l2_ctrl_handler_free(&sc235hgs->ctrl_handler);
	mutex_destroy(&sc235hgs->mutex);

	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		__sc235hgs_power_off(sc235hgs);
	pm_runtime_set_suspended(&client->dev);

	return 0;
}

#if IS_ENABLED(CONFIG_OF)
static const struct of_device_id sc235hgs_of_match[] = {
	{ .compatible = "smartsens,sc235hgs" },
	{},
};
MODULE_DEVICE_TABLE(of, sc235hgs_of_match);
#endif

static const struct i2c_device_id sc235hgs_match_id[] = {
	{ "smartsens,sc235hgs", 0 },
	{ },
};

static struct i2c_driver sc235hgs_i2c_driver = {
	.driver = {
		.name = SC235HGS_NAME,
		.pm = &sc235hgs_pm_ops,
		.of_match_table = of_match_ptr(sc235hgs_of_match),
	},
	.probe		= &sc235hgs_probe,
	.remove		= &sc235hgs_remove,
	.id_table	= sc235hgs_match_id,
};

module_i2c_driver(sc235hgs_i2c_driver);

MODULE_DESCRIPTION("smartsens sc235hgs sensor driver (xingtun wrist R1)");
MODULE_LICENSE("GPL");
