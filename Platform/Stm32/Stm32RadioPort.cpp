#include "Stm32RadioPort.hpp"
extern "C" void Error_Handler(void);
namespace {
SPI_HandleTypeDef radioSpi{};
volatile uint32_t irqCount=0;
}
extern "C" void radio_board_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();__HAL_RCC_GPIOB_CLK_ENABLE();__HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SPI2_CLK_ENABLE();__HAL_RCC_TIM2_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOB,GPIO_PIN_12,GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOC,GPIO_PIN_7,GPIO_PIN_SET);
    GPIO_InitTypeDef gpio{};
    gpio.Pin=GPIO_PIN_12;gpio.Mode=GPIO_MODE_OUTPUT_PP;gpio.Pull=GPIO_NOPULL;
    gpio.Speed=GPIO_SPEED_FREQ_HIGH;HAL_GPIO_Init(GPIOB,&gpio);
    gpio.Pin=GPIO_PIN_7;HAL_GPIO_Init(GPIOC,&gpio);
    gpio.Pin=GPIO_PIN_13|GPIO_PIN_14|GPIO_PIN_15;gpio.Mode=GPIO_MODE_AF_PP;
    gpio.Alternate=GPIO_AF5_SPI2;HAL_GPIO_Init(GPIOB,&gpio);
    gpio.Pin=GPIO_PIN_0;gpio.Mode=GPIO_MODE_IT_RISING_FALLING;gpio.Pull=GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA,&gpio);
    gpio.Pin=GPIO_PIN_1;gpio.Mode=GPIO_MODE_ANALOG;gpio.Pull=GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA,&gpio); // Additional wire from CC1125 GPIO1/SO
    __HAL_RCC_ADC1_CLK_ENABLE();
    HAL_NVIC_SetPriorityGrouping(NVIC_PRIORITYGROUP_4);
    HAL_NVIC_SetPriority(SysTick_IRQn,0,0);
    HAL_NVIC_SetPriority(EXTI0_IRQn,5,0);HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    radioSpi.Instance=SPI2;
    radioSpi.Init.Mode=SPI_MODE_MASTER;
    radioSpi.Init.Direction=SPI_DIRECTION_2LINES;
    radioSpi.Init.DataSize=SPI_DATASIZE_8BIT;
    radioSpi.Init.CLKPolarity=SPI_POLARITY_LOW;
    radioSpi.Init.CLKPhase=SPI_PHASE_1EDGE;
    radioSpi.Init.NSS=SPI_NSS_SOFT;
    radioSpi.Init.BaudRatePrescaler=SPI_BAUDRATEPRESCALER_32;
    radioSpi.Init.FirstBit=SPI_FIRSTBIT_MSB;
    radioSpi.Init.TIMode=SPI_TIMODE_DISABLE;
    radioSpi.Init.CRCCalculation=SPI_CRCCALCULATION_DISABLE;
    radioSpi.Init.CRCPolynomial=7;
    if(HAL_SPI_Init(&radioSpi)!=HAL_OK) Error_Handler();
    // APB1 timers run at 2*PCLK1 when APB1 is divided.
    const uint32_t timerClock=HAL_RCC_GetPCLK1Freq()*((RCC->CFGR & RCC_CFGR_PPRE1)?2u:1u);
    TIM2->CR1=0;TIM2->PSC=timerClock/1000000u-1u;TIM2->ARR=0xFFFFFFFF;
    TIM2->EGR=TIM_EGR_UG;TIM2->SR=0;TIM2->CR1=TIM_CR1_CEN;
}
extern "C" void HAL_GPIO_EXTI_Callback(uint16_t pin) {
    if(pin==GPIO_PIN_0) ++irqCount; // No SPI, logging or blocking work in the ISR
}
extern "C" uint32_t radio_take_irq_count(void) {
    const auto mask=__get_PRIMASK();__disable_irq();
    const auto n=irqCount;irqCount=0;
    if(!mask) __enable_irq();
    return n;
}
namespace radio {
void Stm32RadioPort::select(bool active) {HAL_GPIO_WritePin(GPIOB,GPIO_PIN_12,active?GPIO_PIN_RESET:GPIO_PIN_SET);}
bool Stm32RadioPort::ready() const {return HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_14)==GPIO_PIN_RESET;}
bool Stm32RadioPort::transfer(const uint8_t* tx,uint8_t* rx,size_t size,uint32_t timeoutMs) {
    return HAL_SPI_TransmitReceive(&radioSpi,const_cast<uint8_t*>(tx),rx,uint16_t(size),timeoutMs)==HAL_OK;
}
void Stm32RadioPort::resetPin(bool asserted) {
    if(resetConnected_) HAL_GPIO_WritePin(GPIOC,GPIO_PIN_7,asserted?GPIO_PIN_RESET:GPIO_PIN_SET);
}
void Stm32RadioPort::delayUs(uint32_t us) {
    const auto start=TIM2->CNT;
    while(uint32_t(TIM2->CNT-start)<us) {__NOP();}
}
AnalogResult Stm32RadioPort::readTemperatureMillivolts(float& millivolts) {
    // ADC1 is owned exclusively by this adapter. PA1 remains analog even during SPI.
    if((ADC1->CR2 & ADC_CR2_ADON) || HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_12)!=GPIO_PIN_SET)
        return AnalogResult::Failed;
    GPIO_InitTypeDef gpio{};
    gpio.Pin=GPIO_PIN_14;gpio.Mode=GPIO_MODE_ANALOG;gpio.Pull=GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB,&gpio); // Disable MISO digital input loading during sampling
    const uint32_t savedCommon=ADC1_COMMON->CCR;
    ADC1_COMMON->CCR=(savedCommon & ~ADC_CCR_ADCPRE)|ADC_CCR_ADCPRE_0|ADC_CCR_TSVREFE;
    ADC1->CR1=0;ADC1->CR2=0;ADC1->SQR1=0;ADC1->SQR2=0;
    ADC1->SMPR1=ADC_SMPR1_SMP17; // 480 cycles for VREFINT
    ADC1->SMPR2=ADC_SMPR2_SMP1;  // 480 cycles for high-impedance sensor
    ADC1->CR2=ADC_CR2_ADON;
    delayUs(1000);
    const uint32_t start=millis();
    auto sample=[&](uint8_t channel,uint16_t& value) {
        ADC1->SQR3=channel;ADC1->SR=0;ADC1->CR2|=ADC_CR2_SWSTART;
        while(!(ADC1->SR & ADC_SR_EOC)) {
            if(uint32_t(millis()-start)>=20) return false;
        }
        value=uint16_t(ADC1->DR);return true;
    };
    auto average=[&](uint8_t channel,uint32_t& total) {
        uint16_t value=0;
        if(!sample(channel,value)) return false; // Discard first conversion after mux change
        total=0;
        for(unsigned i=0;i<32;++i) {
            if(!sample(channel,value)) return false;
            total+=value;
        }
        return true;
    };
    uint32_t reference=0,sensor=0;
    const bool success=average(17,reference) && average(1,sensor);
    ADC1->CR2=0;ADC1->SR=0;ADC1_COMMON->CCR=savedCommon;
    gpio.Mode=GPIO_MODE_AF_PP;gpio.Alternate=GPIO_AF5_SPI2;gpio.Speed=GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB,&gpio); // Restore MISO on every exit after switching it
    // STM32F411 factory VREFINT sample at VDDA=3.3 V, DS10314 table 75.
    const uint16_t calibration=*reinterpret_cast<const uint16_t*>(0x1FFF7A2AUL);
    if(!success || !reference || !calibration || calibration==0xFFFF) return AnalogResult::Failed;
    const float vdda=3300.0f*calibration*32.0f/reference;
    if(vdda<2000 || vdda>3600) return AnalogResult::Failed;
    millivolts=(sensor/32.0f)*vdda/4095.0f;
    return AnalogResult::Ok;
}
}
