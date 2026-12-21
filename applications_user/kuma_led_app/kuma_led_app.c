#include "led_driver.h"
#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/variable_item_list.h>

#define LEDS 8
#define EFFECTS 36
#define TAG "KumaLED" // standalone FAP build; rebuild artifact path fix

typedef struct {
    ViewDispatcher* dispatcher;
    Submenu* menu;
    VariableItemList* settings;
    LedDriver* driver;
    FuriThread* thread;
    FuriMutex* mutex;
    volatile bool running;
    uint8_t effect, speed, brightness;
} App;

static const char* const names[EFFECTS] = {
 "Solid Red","Solid Green","Solid Blue","Solid White","Rainbow","Rainbow Chase",
 "Gradient","Color Wave","Breathing","Color Wipe","Theater Chase","Alternating",
 "Scanner","Dual Scanner","Sparkle","Twinkle","Confetti","Warm Pulse",
 "Running Lights","Meteor","Fire","Embers","Ocean","Aurora",
 "Comet","Ripple","Pulse","Strobe","Police","Sunset",
 "Candy Cane","Sine Wave","Pastel Flow","Juggle","Heartbeat","Palette Shift"
};
static const char* const speeds[]={"Slow","Normal","Fast","Very fast"};
static const uint8_t brightnesses[]={5,10,20,35,50,75,100};
static const char* const brightness_names[]={"5%","10%","20%","35%","50%","75%","100%"};

static uint32_t wheel(uint8_t p) {
    if(p<85) return ((uint32_t)(255-p*3)<<16)|((uint32_t)(p*3));
    if(p<170){p-=85; return ((uint32_t)(p*3)<<8)|(255-p*3);}
    p-=170; return ((uint32_t)(255-p*3)<<16)|((uint32_t)(255-p*3)<<8);
}
static uint32_t rgb(uint8_t r,uint8_t g,uint8_t b){return ((uint32_t)r<<16)|((uint32_t)g<<8)|b;}
static uint32_t scale(uint32_t c,uint8_t b){
 return ((((c>>16)&255)*b/100)<<16)|((((c>>8)&255)*b/100)<<8)|((c&255)*b/100);
}
static uint32_t mix(uint32_t a,uint32_t b,uint8_t t){
 uint8_t r=((a>>16)&255)+(((int)((b>>16)&255)-((a>>16)&255))*t)/255;
 uint8_t g=((a>>8)&255)+(((int)((b>>8)&255)-((a>>8)&255))*t)/255;
 uint8_t bl=(a&255)+(((int)(b&255)-(a&255))*t)/255;
 return rgb(r,g,bl);
}
static uint32_t pixel(uint8_t e,uint32_t i,uint32_t p){
 uint8_t q=(uint8_t)(p*5+i*19);
 uint32_t c=0;
 switch(e){
 case 0:c=0xFF0000;break; case 1:c=0x00FF00;break; case 2:c=0x0000FF;break; case 3:c=0xFFFFFF;break;
 case 4:c=wheel((uint8_t)(i*32+p*2));break;
 case 5:c=wheel((uint8_t)(i*32+p*7));break;
 case 6:c=mix(0xFF1800,0x0018FF,(uint8_t)(i*36+p*2));break;
 case 7:c=wheel((uint8_t)(i*23+p*4));break;
 case 8:{uint8_t v=(uint8_t)(40+((p*3)%216));if(v>128)v=256-v;c=rgb(v,v/2,v/4);break;}
 case 9:c=(i<=(p%LEDS))?wheel((uint8_t)(p*8)):0;break;
 case 10:c=((i+p)%3==0)?0xFFFFFF:0x001020;break;
 case 11:c=(i&1)?0xFF2400:0x00A0FF;break;
 case 12:{uint32_t h=p%(LEDS*2-2);if(h>=LEDS)h=LEDS*2-2-h;c=i==h?0xFFFFFF:0x080018;break;}
 case 13:c=(i==p%LEDS||i==(LEDS-1-p%LEDS))?0x00C8FF:0;break;
 case 14:c=((i*17+p*29)%31<3)?0xFFFFFF:0x001020;break;
 case 15:c=((i*13+p*7)%23<4)?wheel(q):0x000008;break;
 case 16:c=((i*11+p*13)%17<3)?wheel(q):0;break;
 case 17:c=rgb(255,(uint8_t)(60+(p*5)%100),10);break;
 case 18:{uint8_t v=(uint8_t)(80+((i*37+p*9)%176));c=rgb(v,v,v);break;}
 case 19:{uint32_t d=(p%LEDS+LEDS-i)%LEDS;uint8_t v=d<4?255-d*55:0;c=rgb(v,v,v);break;}
 case 20:{uint8_t v=(uint8_t)((i*29+p*7)%180);c=rgb(180+v/3,v/2,4);break;}
 case 21:{uint8_t v=(uint8_t)((i*31+p*5)%100);c=rgb(v*2,v/3,0);break;}
 case 22:c=mix(0x001044,0x00D8C8,(uint8_t)(i*31+p*3));break;
 case 23:c=mix(0x100050,0x00A0B0,(uint8_t)(i*29+p*5));break;
 case 24:{uint32_t d=(p%LEDS+LEDS-i)%LEDS;c=d<4?scale(0x40A0FF,(uint8_t)(100-d*24)):0;break;}
 case 25:{uint32_t d=(p/3)%LEDS;uint32_t dist=(i+LEDS-d)%LEDS;c=dist<3?scale(0x00A8FF,(uint8_t)(100-dist*30)):0;break;}
 case 26:{uint8_t v=(uint8_t)(60+((p*7)%190));if(v>125)v=250-v;c=scale(0x40A0FF,v);break;}
 case 27:c=(p%12<2)?0xFFFFFF:0;break;
 case 28:c=((p/4+i/2)%2)?0xFF0000:0x0000FF;break;
 case 29:c=mix(0xFF3000,0x300060,(uint8_t)(i*31+p*2));break;
 case 30:c=(i+p/3)%2?0xFF1800:0xFFF0A0;break;
 case 31:c=rgb((uint8_t)(128+127*(int8_t)(i*17+p*5)/127),80,200);break;
 case 32:c=mix(0xFFB0C8,0x40D8D0,(uint8_t)(i*31+p*3));break;
 case 33:c=(i==(p/2)%LEDS||i==(LEDS-1-(p/2)%LEDS))?wheel(q):0;break;
 case 34:{uint8_t v=(p%16<4)?100:((p%16<8)?25:0);c=scale(0xFF2040,v);break;}
 case 35:c=wheel((uint8_t)(p*3+i*11));break;
 }
 return c;
}
static int32_t render_thread(void* ctx){
 App* a=ctx; uint32_t phase=0;
 while(a->running){
  furi_mutex_acquire(a->mutex,FuriWaitForever);
  uint8_t e=a->effect,b=brightnesses[a->brightness],s=a->speed;
  furi_mutex_release(a->mutex);
  for(uint32_t i=0;i<LEDS;i++) led_driver_set_led(a->driver,i,scale(pixel(e,i,phase),b));
  led_driver_transmit(a->driver,true);
  phase+=(uint32_t)(s+1);
  furi_delay_ms((uint32_t[]){110,75,45,25}[s]);
 }
 return 0;
}
static void led_power_on(void){
 uint8_t attempts=5;
 while(--attempts>0){
  if(furi_hal_power_enable_otg()) break;
 }
}
static void led_power_off(void){
 if(furi_hal_power_is_otg_enabled()) furi_hal_power_disable_otg();
}
static void stop_leds(App* a){
 if(!a->running)return;
 a->running=false;
 furi_thread_join(a->thread);
 furi_thread_free(a->thread); a->thread=NULL;
 for(uint32_t i=0;i<LEDS;i++)led_driver_set_led(a->driver,i,0);
 led_driver_transmit(a->driver,true);
 furi_hal_gpio_write(&gpio_ext_pc3,false);
 furi_delay_us(80);
 furi_hal_gpio_init(&gpio_ext_pc3,GpioModeAnalog,GpioPullNo,GpioSpeedLow);
 led_driver_free(a->driver);a->driver=NULL;
 led_power_off();
}
static void start_leds(App* a){
 if(a->running)return;
 led_power_on();
 a->driver=led_driver_alloc(LEDS,&gpio_ext_pc3);
 a->running=true;
 a->thread=furi_thread_alloc();
 furi_thread_set_name(a->thread,"KumaLED");
 furi_thread_set_stack_size(a->thread,2048);
 furi_thread_set_callback(a->thread,render_thread);
 furi_thread_set_context(a->thread,a);
 furi_thread_start(a->thread);
}
static uint32_t menu_back(void* c){UNUSED(c);return VIEW_NONE;}
static uint32_t settings_back(void* c){UNUSED(c);return 0;}
static void menu_cb(void* c,uint32_t i){App*a=c;if(i==0)start_leds(a);else if(i==1)stop_leds(a);else view_dispatcher_switch_to_view(a->dispatcher,1);}
static void effect_changed(VariableItem*i){App*a=variable_item_get_context(i);furi_mutex_acquire(a->mutex,FuriWaitForever);a->effect=variable_item_get_current_value_index(i);uint8_t e=a->effect;furi_mutex_release(a->mutex);variable_item_set_current_value_text(i,names[e]);}
static void speed_changed(VariableItem*i){App*a=variable_item_get_context(i);furi_mutex_acquire(a->mutex,FuriWaitForever);a->speed=variable_item_get_current_value_index(i);uint8_t s=a->speed;furi_mutex_release(a->mutex);variable_item_set_current_value_text(i,speeds[s]);}
static void bright_changed(VariableItem*i){App*a=variable_item_get_context(i);furi_mutex_acquire(a->mutex,FuriWaitForever);a->brightness=variable_item_get_current_value_index(i);uint8_t b=a->brightness;furi_mutex_release(a->mutex);variable_item_set_current_value_text(i,brightness_names[b]);}
int32_t kuma_led_app(void* context){
 UNUSED(context);App a={0};a.brightness=2;a.mutex=furi_mutex_alloc(FuriMutexTypeNormal);
 Gui*gui=furi_record_open(RECORD_GUI);a.dispatcher=view_dispatcher_alloc();view_dispatcher_attach_to_gui(a.dispatcher,gui,ViewDispatcherTypeFullscreen);
 a.menu=submenu_alloc();submenu_add_item(a.menu,"Start LEDs (8)",0,menu_cb,&a);submenu_add_item(a.menu,"Stop LEDs",1,menu_cb,&a);submenu_add_item(a.menu,"Settings",2,menu_cb,&a);view_set_previous_callback(submenu_get_view(a.menu),menu_back);view_dispatcher_add_view(a.dispatcher,0,submenu_get_view(a.menu));
 a.settings=variable_item_list_alloc();
 VariableItem*it=variable_item_list_add(a.settings,"Effect",EFFECTS,effect_changed,&a);variable_item_set_current_value_text(it,names[0]);
 it=variable_item_list_add(a.settings,"Speed",4,speed_changed,&a);variable_item_set_current_value_text(it,speeds[0]);
 it=variable_item_list_add(a.settings,"Brightness",COUNT_OF(brightnesses),bright_changed,&a);variable_item_set_current_value_text(it,brightness_names[a.brightness]);
 view_set_previous_callback(variable_item_list_get_view(a.settings),settings_back);view_dispatcher_add_view(a.dispatcher,1,variable_item_list_get_view(a.settings));
 view_dispatcher_switch_to_view(a.dispatcher,0);view_dispatcher_run(a.dispatcher);
 stop_leds(&a);
 view_dispatcher_remove_view(a.dispatcher,1);view_dispatcher_remove_view(a.dispatcher,0);variable_item_list_free(a.settings);submenu_free(a.menu);view_dispatcher_free(a.dispatcher);furi_record_close(RECORD_GUI);furi_mutex_free(a.mutex);
 return 0;
}
