#include "Soft_i2c.h"
static void I2C1_LockInit(void)
{

}

static void I2C1_Lock(void)
{
    taskDISABLE_INTERRUPTS();//禁用中断
}

static void I2C1_Unlock(void)
{
    taskENABLE_INTERRUPTS();//允许中断
}

// 适用于72MHz
static void delay_us(uint32_t us)
{
	uint16_t i = 0;
	
	while(us--)
	{
		i = 10; //自己定义
		while(i--);
	}
}

//I2c总线句柄，就是将struct I2C_BusTypeDef i2c1这个结构体的内容赋初值
struct I2C_BusTypeDef i2c1 = 
{
	.gpiox = I2C1_SCL_GPIO_Port,
	.sda_gpio_pin = I2C1_SDA_Pin,
	.scl_gpio_pin = I2C1_SCL_Pin,
	.retries = 3,
	.udelay = (void (*)(uint32_t))delay_us,
	.lockInit = I2C1_LockInit,
	.lock = I2C1_Lock,
	.unlock = I2C1_Unlock,
};

//初始化i2c硬件，就是配置sda,scl的GPIO
static void I2C_BusHardwareInitialize(struct I2C_BusTypeDef *bus)
{
	GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.Pin = bus->scl_gpio_pin | bus->sda_gpio_pin;
    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_OD;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    
    HAL_GPIO_Init(bus->gpiox, &GPIO_InitStruct);

    HAL_GPIO_WritePin(bus->gpiox, bus->scl_gpio_pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(bus->gpiox, bus->sda_gpio_pin, GPIO_PIN_SET);
	
    if (bus->lockInit)bus->lockInit();
}
//SDA设置输出模式GPIO初始化
static inline void SDA_SetOutMode(struct I2C_BusTypeDef *bus)
{
	GPIO_InitTypeDef GPIO_InitStruct;
	
	GPIO_InitStruct.Pin = bus->sda_gpio_pin;
	GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_OD;
	GPIO_InitStruct.Pull = GPIO_NOPULL;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(bus->gpiox, &GPIO_InitStruct);
}

//SDA设置输入模式GPIO初始化
static inline void SDA_SetInMode(struct I2C_BusTypeDef *bus)
{
	GPIO_InitTypeDef GPIO_InitStruct;
	
	GPIO_InitStruct.Pin = bus->sda_gpio_pin;
	GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
	GPIO_InitStruct.Pull = GPIO_NOPULL;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(bus->gpiox, &GPIO_InitStruct);
}

//读取SDA数据
static inline uint8_t GET_SDA(struct I2C_BusTypeDef *bus)
{
	return HAL_GPIO_ReadPin(bus->gpiox, bus->sda_gpio_pin);
}
//SDA写入低电平
static inline void SDA_L(struct I2C_BusTypeDef *bus)
{
    HAL_GPIO_WritePin(bus->gpiox, bus->sda_gpio_pin, GPIO_PIN_RESET);
}
//SDA写入高电平
static inline void SDA_H(struct I2C_BusTypeDef *bus)
{
    HAL_GPIO_WritePin(bus->gpiox, bus->sda_gpio_pin, GPIO_PIN_SET);
}
//SCL低电平
static inline void SCL_L(struct I2C_BusTypeDef *bus)
{
    HAL_GPIO_WritePin(bus->gpiox, bus->scl_gpio_pin, GPIO_PIN_RESET);
}
//SCL高电平
static inline void SCL_H(struct I2C_BusTypeDef *bus)
{
    HAL_GPIO_WritePin(bus->gpiox, bus->scl_gpio_pin, GPIO_PIN_SET);
}

//I2C起始信号,之前已经拉高了信号
static inline void I2C_Start(struct I2C_BusTypeDef *bus)
{
    SDA_L(bus);
    bus->udelay(1);
    SCL_L(bus);
}

//I2C复位
static inline void I2C_Restart(struct I2C_BusTypeDef *bus)
{
    SDA_H(bus);// 1. 先将SDA和SCL拉高，确保总线空闲（符合I2C空闲状态定义）
    SCL_H(bus);
    bus->udelay(1);
    SDA_L(bus);// 2. SCL高电平期间，SDA从高→低（核心：产生下降沿
    bus->udelay(1);
    SCL_L(bus);// 3. 拉低SCL，进入数据传输阶段（后续数据在SCL低电平时准备）
}

static inline void I2C_Stop(struct I2C_BusTypeDef *bus)
{
	SDA_L(bus);//确保 SDA 处于低电平，为后续的 “上升沿” 做准备（停止信号的核心是 SDA 从低到高的跳变）。
	bus->udelay(1);
	SCL_H(bus);
	bus->udelay(1);
	SDA_H(bus);
	bus->udelay(1);
}
static inline uint8_t I2C_WaitACK(struct I2C_BusTypeDef *bus)
{
	uint8_t ack;

	SDA_H(bus);// 1. 先释放SDA（主机不再驱动，交给从机控制）
	bus->udelay(1);
	SCL_H(bus); // 2. 拉高SCL，进入ACK检测窗口（此时读取的是从机真实电平）
	SDA_SetInMode(bus);// 3. 切换SDA为输入模式
	ack = !GET_SDA(bus); // 4. 读取SDA电平：低电平=ACK（从机拉低），高电平=NACK
	SDA_SetOutMode(bus); // 6. 切换SDA回输出模式（为后续主机驱动SDA做准备）
	SCL_L(bus);

	return ack;
}
static inline void I2C_SendAckOrNack(struct I2C_BusTypeDef *bus, int ack)
{
	if (ack)
		SDA_L(bus);
	bus->udelay(1);
	SCL_H(bus);
	SCL_L(bus);
}

static uint8_t I2C_WriteByte(struct I2C_BusTypeDef *bus, uint8_t data)
{
	uint8_t mask;
	
	for (mask = 0x80; mask != 0; mask >>= 1)
	{
		SCL_L(bus);
		data & mask ? SDA_H(bus) : SDA_L(bus);
		bus->udelay(1);
		SCL_H(bus);
	}
	SCL_L(bus);
	bus->udelay(1);

	return I2C_WaitACK(bus);
}

static uint8_t I2C_ReadByte(struct I2C_BusTypeDef *bus)
{
	uint8_t mask;
	uint8_t data = 0;

	SDA_H(bus);
	bus->udelay(1);
	SDA_SetInMode(bus);
	for (mask = 0x80; mask != 0; mask >>= 1) 
	{
		SCL_H(bus);
		if (GET_SDA(bus)) data |= mask;
		SCL_L(bus);
		bus->udelay(1);
	}
	SDA_SetOutMode(bus);

	return data;
}

static uint16_t I2C_SendBytes(struct I2C_BusTypeDef *bus, struct I2C_MessageTypeDef *msg)
{
	uint8_t ret;
	const uint8_t *ptr = msg->buf;
	uint16_t bytes = 0, count = msg->tLen;
	
	while (count > 0)
	{
		if (msg->flags & I2C_CONTROL_BYTE && I2C_WriteByte(bus, msg->cByte) == 0) //若有I2C_CONTROL_BYTE标志，发送控制字节
		{
			printf("send byte:NACK.");
			break;
		}

		ret = msg->flags & I2C_SAME_BYTE ? I2C_WriteByte(bus, msg->sByte) : I2C_WriteByte(bus, *ptr) , ptr++;
		
		if ((ret > 0) || (msg->flags & I2C_IGNORE_NACK && (ret == 0)))
		{
			count --;			
			bytes ++;
		}
		else if (ret == 0)
		{
			printf("send byte:NACK.");
			break;
		}
	}

	return bytes;
}

static uint16_t I2C_RecvBytes(struct I2C_BusTypeDef *bus, struct I2C_MessageTypeDef *msg)
{
	uint8_t val;
	uint8_t *ptr = msg->buf;
	uint16_t bytes = 0, count = msg->tLen;

	while (count > 0)
	{
		val = I2C_ReadByte(bus);
		*ptr = val;
		bytes ++;
		
		ptr++;
		count--;

		printf("0x%02x,%s",val, (msg->flags & I2C_NO_READ_ACK) ?
							"(No ACK/NACK)" : (count ? "ACK" : "NACK"));
							
		if (!(msg->flags & I2C_NO_READ_ACK))
		{
			I2C_SendAckOrNack(bus, count);
		}
	}

	return bytes;
}

static uint8_t I2C_SendAddress(struct I2C_BusTypeDef *bus, uint8_t addr, uint32_t retries)
{
	uint8_t i, ret = 0;

	for (i = 0; i <= retries; i++)
	{
		ret = I2C_WriteByte(bus, addr);
		if (ret == 1)
		{
			printf("response ok.");
			break;
		}
		else if (i == retries)
		{
			printf("no response, please check slave device.");
			break;
		}
		printf("no response, attempt to resend the address. number:%d.", i);
		I2C_Stop(bus);
		bus->udelay(1);
		I2C_Start(bus);
	}

	return ret;
}

static uint8_t I2C_BitSendAddress(struct I2C_BusTypeDef *bus, struct I2C_MessageTypeDef *msg)
{
	uint8_t ret, retries, addr1, addr2;
	uint8_t flags = msg->flags;
	uint8_t ignore_nack = msg->flags & I2C_IGNORE_NACK;


	retries = ignore_nack ? 0 : bus->retries;

	if (flags & I2C_ADDR_10BIT)
	{
		addr1 = 0xf0 | ((msg->addr >> 7) & 0x06);
		addr2 = msg->addr & 0xff;

		printf("addr1: %d, addr2: %d", addr1, addr2);

		ret = I2C_SendAddress(bus, addr1, retries);
		if ((ret != 1) && !ignore_nack)
		{
			printf("NACK: sending first addr");
			return 0;
		}

		ret = I2C_WriteByte(bus, addr2);
		if ((ret != 1) && !ignore_nack)
		{
			printf("NACK: sending second addr");
			return 0;
		}
		if (flags & I2C_RD)
		{
			printf("send repeated start condition");
			I2C_Restart(bus);
			addr1 |= 0x01;
			ret = I2C_SendAddress(bus, addr1, retries);
			if ((ret != 1) && !ignore_nack)
			{
				printf("NACK: sending repeated addr");
				return 0;
			}
		}
	}
	else
	{
		/* 7-bit addr */
		addr1 = msg->addr << 1;
		if (flags & I2C_RD)
				addr1 |= 1;
		ret = I2C_SendAddress(bus, addr1, retries);
		if ((ret != 1) && !ignore_nack)
				return 0;
	}

	return 1;
}

//传输消息，如果传输成功返回总的消息数量，失败返回0
uint32_t I2C_TransferMessages(struct I2C_BusTypeDef *bus, struct I2C_MessageTypeDef msgs[], uint32_t num)
{
	struct I2C_MessageTypeDef *msg;
	uint32_t i, ret = 0;
	uint8_t ignore_nack;

	if (NULL == bus || NULL == msgs || num == 0)return ret;

	if (bus->lock) bus->lock();

	for (i = 0; i < num; i++)
	{
		msg = &msgs[i];
		ignore_nack = msg->flags & I2C_IGNORE_NACK;
		if (!(msg->flags & I2C_NO_START))
		{
			if (i)
			{
				I2C_Restart(bus);
			}
			else
			{
				printf("send start condition");
				I2C_Start(bus);
			}
			ret = I2C_BitSendAddress(bus, msg);
			if ((ret != 1) && !ignore_nack)
			{
				printf("receive NACK from device addr 0x%02x msg %d", msgs[i].addr, i);
				goto out;
			}
		}
		if (msg->flags & I2C_RD)
		{
			ret = I2C_RecvBytes(bus, msg);
			msg->rLen = ret;
			printf("read %d byte%s", ret, ret == 1 ? "" : "s");
		}
		else
		{
			ret = I2C_SendBytes(bus, msg);	
			msg->rLen = ret;
			printf("write %d byte%s", ret, ret == 1 ? "" : "s");			
			if (msg->rLen != msg->tLen)
			{
				ret = 0;
				goto out;
			}
			
		}
	}
	ret = i;

out:        //输出
	if (!(msg->flags & I2C_NO_STOP))
	{
		printf("send stop condition");
		I2C_Stop(bus);
	}

	if(bus->unlock) bus->unlock();
	
	return ret;
}

int I2C_BusInitialize(void)
{
	I2C_BusHardwareInitialize(&i2c1);
	
	return 0;
}


