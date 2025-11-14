#include <avr/io.h>
#include <avr/interrupt.h>
#include <string.h>  // For strcpy
#define F_CPU 16000000UL  // 16MHz
#define BAUD 115200
// UBRR_VAL = 8 for ~111k baud (-3.55% error); or rounding: UBRR_VAL = 16000000/(16*115200) -1 round-off to 8
#define UBRR_VAL 8
// Pin mappings (Uno): BUZZER=PB0(8), ALERT=PB4(12), HEART=PB5(13)
// Analog: PULSE A0 (PC0/ADC0), SOUND A1 (PC1/ADC1)
volatile unsigned long timer0_overflow_count = 0;
ISR(TIMER0_OVF_vect) {
  timer0_overflow_count++;
}
unsigned long get_millis(void) {
  uint8_t tcnt = TCNT0;  // Snapshot (approx atomic)
  unsigned long overflows = timer0_overflow_count;
  unsigned long total_ticks = (overflows << 8) | tcnt;
  return (total_ticks * 16UL) / 1000UL;  // Precise: 62,500 ticks/s * 16 / 1000 = 1,000 ms/s
}
void setup_timer(void) {
  TCCR0B = (1 << CS02);  // Prescaler 256
  TIMSK0 = (1 << TOIE0); // Overflow interrupt
  TCNT0 = 0;             // Reset counter
}
void uart_init(void) {
  UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);  // 8N1
  UBRR0H = (uint8_t)(UBRR_VAL >> 8);
  UBRR0L = (uint8_t)UBRR_VAL;
  UCSR0B = (1 << TXEN0);
 
}
void uart_tx_char(char c) {
  while (!(UCSR0A & (1 << UDRE0)));
  UDR0 = c;
}
void uart_tx_string(const char* str) {
  while (*str) uart_tx_char(*str++);
}
void uart_tx_uint(unsigned long num) {
  if (num == 0) {
    uart_tx_char('0');
    return;
  }
  char buf[12];
  uint8_t i = 0;
  do {
    buf[i++] = (num % 10) + '0';
    num /= 10;
  } while (num > 0);
  while (i--) uart_tx_char(buf[i]);
}

void adc_init(void) {
  ADMUX = (1 << REFS0);  // AVcc ref, right-adjust result
  ADCSRA = (1 << ADEN) | (1 << ADPS2) | (1 << ADPS1) | (1 << ADPS0);  // Enable, prescaler 128 (~9kHz)
}

uint16_t analog_read(uint8_t channel) {
  ADMUX = (ADMUX & 0xF0) | (channel & 0x07);  // Select ADC channel 0-7
  ADCSRA |= (1 << ADSC);                     // Start single conversion
  while (ADCSRA & (1 << ADSC));              // Wait for completion
  return ADC;                                // 10-bit result (0-1023)
}

int main(void) {
  sei();  // Enable global interrupts
  
  // Timer for get_millis()
  setup_timer();
  
  // UART for output
  uart_init();
  uart_tx_string("Drag&Drop Vital Monitor Ready!\r\n");
  uart_tx_string("Time(ms),BPM,BreathRate,State\r\n");
  
  // ADC for analogs
  adc_init();
  
  // Digital pins: Set as outputs (PB0=buzzer, PB4=alert, PB5=heart)
  DDRB |= (1 << PB0) | (1 << PB4) | (1 << PB5);
  PORTB &= ~((1 << PB0) | (1 << PB4) | (1 << PB5));  // Initial LOW
  
  unsigned long lastSoundPrint = 0;
  unsigned long lastHeart = 0;
  unsigned long lastPrint = 0;
  char state_str[10] = "NORMAL";
  
  while (1) {  // Main loop
    unsigned long now = get_millis();
    
    // Pulse average (ADC0 = A0)
    uint16_t pulseSum = 0;
    for (uint8_t i = 0; i < 5; i++) {
      pulseSum += analog_read(0);
      _delay_ms(10);
    }
    uint16_t pulse = pulseSum / 5;
    
    // Sound (ADC1 = A1)
    uint16_t sound = analog_read(1);
    
    if (now - lastSoundPrint > 5000) {
      uart_tx_string("Raw Sound: ");
      uart_tx_uint(sound);
      uart_tx_string("\r\n");
      lastSoundPrint = now;
    }
    
    // BPM logic
    uint16_t bpm = 0;
   strcpy(state_str, "NORMAL");
   if (pulse < 750) {
  strcpy(state_str, "NO_CONTACT");
  } else {
  // Manual mapping: map(pulse, 750, 1023, 0, 120)
  // Formula: (pulse - 750) * 120 / 273
  int32_t temp = ((int32_t)(pulse - 750) * 120) / 273;
  bpm = (uint16_t)temp;  // Safe cast since result is 0-120
  //bpm = 110;
}
     
    // Breath mapping (manual map(sound, 40,80,10,25) + constrain)
    int32_t temp = ((int32_t)(sound - 40) * 15) / 40 + 10;  // Avoid overflow
    int16_t breath = (temp < 10 ? 10 : (temp > 25 ? 25 : (int16_t)temp));
    
    // Heart LED toggle (~60000 / bpm ms interval)
    if (bpm > 0 && now - lastHeart > (60000UL / bpm)) {
      PORTB ^= (1 << PB5);  // Toggle PB5
      lastHeart = now;
    }
    
    // Alerts: Default LOW
    PORTB &= ~((1 << PB0) | (1 << PB4));
    
    if (bpm > 100 || breath > 15) {
      strcpy(state_str, "HIGH");
      PORTB |= (1 << PB0) | (1 << PB4);  // Buzzer & alert HIGH
    } else if (bpm > 0 && bpm < 40 || breath < 10) {
      strcpy(state_str, "LOW");
      PORTB |= (1 << PB0) | (1 << PB4);  // Buzzer & alert HIGH
    }
    
    // CSV output every 2s
    if (now - lastPrint > 2000) {
      uart_tx_uint(now);
      uart_tx_char(',');
      uart_tx_uint(bpm);
      uart_tx_char(',');
      uart_tx_uint(breath);
      uart_tx_char(',');
      uart_tx_string(state_str);
      uart_tx_string("\r\n");
      lastPrint = now;
    }
  }
  
  return 0;  // Unreachable
}