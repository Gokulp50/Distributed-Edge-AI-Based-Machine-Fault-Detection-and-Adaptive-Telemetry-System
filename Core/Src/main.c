/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include "NanoEdgeAI.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define RX_BUF_SIZE         320
#define TX_BUF_SIZE         160
#define LEARNING_ITERATIONS 12
#define NEAI_BUF_LEN        (NEAI_INPUT_SIGNAL_LENGTH * NEAI_INPUT_AXIS_NUMBER)
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
static char rx_buf[RX_BUF_SIZE];
static char tx_buf[TX_BUF_SIZE];
static uint16_t rx_idx = 0;

static float neai_buffer[NEAI_BUF_LEN];
static uint16_t neai_idx = 0;
static uint16_t learn_count = 0;
static uint8_t neai_similarity = 100;
static bool neai_ready = false;
static bool neai_has_score = false;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
static float parse_json_float(const char *json, const char *key, float fallback)
{
    char token[24];
    snprintf(token, sizeof(token), "\"%s\":", key);
    const char *pos = strstr(json, token);
    if (!pos) return fallback;
    pos += strlen(token);
    while (*pos == ' ') pos++;
    if (strncmp(pos, "null", 4) == 0) return fallback;
    return strtof(pos, NULL);
}

static bool has_json_key(const char *json, const char *key)
{
    char token[24];
    snprintf(token, sizeof(token), "\"%s\":", key);
    return (strstr(json, token) != NULL);
}

static int parse_json_int(const char *json, const char *key, int fallback)
{
    char token[24];
    snprintf(token, sizeof(token), "\"%s\":", key);
    const char *pos = strstr(json, token);
    if (!pos) return fallback;
    pos += strlen(token);
    while (*pos == ' ') pos++;
    if (strncmp(pos, "null", 4) == 0) return fallback;
    return atoi(pos);
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Fallback scorer used during NanoEdge learning or if raw ax/ay/az aren't in the JSON */
static float compute_anomaly_score_fallback(float rms, float peak, float crest)
{
    float s_rms   = clampf((rms - 0.015f) / 0.15f, 0.0f, 1.0f);
    float s_peak  = clampf((peak - 0.04f) / 0.40f, 0.0f, 1.0f);
    float s_crest = clampf((crest - 3.0f) / 5.0f, 0.0f, 1.0f);
    return clampf(0.55f * s_rms + 0.30f * s_peak + 0.15f * s_crest, 0.0f, 1.0f);
}

static void process_esp_packet(const char *line)
{
    int mpu_ok  = parse_json_int(line, "mpu_ok", 1);
    float rms   = parse_json_float(line, "rms", 0.0f);
    float peak  = parse_json_float(line, "peak", 0.0f);
    float crest = parse_json_float(line, "crest", 0.0f);

    if (mpu_ok == 0) {
        int len = snprintf(tx_buf, sizeof(tx_buf),
            "{\"machine_state\":\"SENSOR_ERROR\",\"severity\":\"ERROR\","
            "\"anomaly_score\":null,\"report_interval_ms\":500}\n");
        HAL_UART_Transmit(&huart2, (uint8_t *)tx_buf, (uint16_t)len, 100);
        return;
    }

    /* Check for raw 3-axis accelerometer keys from the ESP8266 JSON */
    bool has_axes = false;
    float ax = 0.0f, ay = 0.0f, az = 0.0f;

    if (has_json_key(line, "accel_x_g") && has_json_key(line, "accel_y_g") && has_json_key(line, "accel_z_g")) {
        ax = parse_json_float(line, "accel_x_g", 0.0f);
        ay = parse_json_float(line, "accel_y_g", 0.0f);
        az = parse_json_float(line, "accel_z_g", 0.0f);
        has_axes = true;
    } else if (has_json_key(line, "ax") && has_json_key(line, "ay") && has_json_key(line, "az")) {
        ax = parse_json_float(line, "ax", 0.0f);
        ay = parse_json_float(line, "ay", 0.0f);
        az = parse_json_float(line, "az", 0.0f);
        has_axes = true;
    }

    /* Feed sample into NanoEdge AI buffer (x0, y0, z0, x1, y1, z1, ...) */
    if (neai_ready && has_axes) {
        if (neai_idx + 2 < NEAI_BUF_LEN) {
            neai_buffer[neai_idx++] = ax;
            neai_buffer[neai_idx++] = ay;
            neai_buffer[neai_idx++] = az;
        }

        if (neai_idx >= NEAI_BUF_LEN) {
            neai_idx = 0;

            if (learn_count < LEARNING_ITERATIONS) {
                neai_anomalydetection_learn(neai_buffer);
                learn_count++;
            } else {
                neai_anomalydetection_detect(neai_buffer, &neai_similarity);
                neai_has_score = true;
            }
        }
    }

    /* Convert NanoEdge similarity (100 = normal, 0 = anomaly) to anomaly_score (0.0 - 1.0) */
    float score;
    if (neai_ready && neai_has_score) {
        score = clampf((100.0f - (float)neai_similarity) / 100.0f, 0.0f, 1.0f);
    } else {
        score = compute_anomaly_score_fallback(rms, peak, crest);
    }

    const char *state    = "NORMAL";
    const char *severity = "INFO";
    int interval_ms      = 500;

    if (score >= 0.70f) {
        state       = "ANOMALY";
        severity    = "CRITICAL";
        interval_ms = 200;
    } else if (score >= 0.45f) {
        state       = "WARNING";
        severity    = "WARNING";
        interval_ms = 350;
    }

    int len = snprintf(tx_buf, sizeof(tx_buf),
        "{\"machine_state\":\"%s\",\"severity\":\"%s\","
        "\"anomaly_score\":%.3f,\"report_interval_ms\":%d}\n",
        state, severity, score, interval_ms);

    HAL_UART_Transmit(&huart2, (uint8_t *)tx_buf, (uint16_t)len, 100);
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_USART3_UART_Init();
  /* USER CODE BEGIN 2 */
  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_12, GPIO_PIN_RESET);

  /* Initialize NanoEdge AI (false = learn from scratch on first 12 buffers;
     set to true only if your library zip includes knowledge.h) */
  enum neai_state neai_err = neai_anomalydetection_init(false);
  neai_ready = (neai_err == NEAI_OK);
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    uint8_t ch;
    if (HAL_UART_Receive(&huart2, &ch, 1, 20) == HAL_OK) {
        if (ch == '\n') {
            rx_buf[rx_idx] = '\0';
            if (rx_idx > 0) {
                HAL_GPIO_WritePin(GPIOD, GPIO_PIN_12, GPIO_PIN_SET);
                process_esp_packet(rx_buf);
                HAL_GPIO_WritePin(GPIOD, GPIO_PIN_12, GPIO_PIN_RESET);
            }
            rx_idx = 0;
        } else if (ch != '\r') {
            if (rx_idx < RX_BUF_SIZE - 1) {
                rx_buf[rx_idx++] = (char)ch;
            } else {
                rx_idx = 0;
            }
        }
    }
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 8;
  RCC_OscInitStruct.PLL.PLLN = 336;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 7;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
