// 非音乐类活动卡片（番茄钟 / 计时器 / 秒表 / 待办清单），统一采用纯净通透曜光极简视觉语言。
impl Renderer{
    fn device_glyph(&mut self,r:Rect,kind:&str,ink:u32){
        let name=match kind{"Mouse"=>"mouse","Keyboard"=>"keyboard","Headphones"=>"headphones","Speaker"=>"speaker","Phone"=>"smartphone","Gamepad"=>"sports_esports","Volume"=>"hard_drive","Caps"=>"keyboard_capslock","Num"=>"dialpad","Mic"=>"mic","MicOff"=>"mic_off","Touchpad"=>"touchpad_mouse",_=>"usb"};
        self.clip(r,0.,(ink>>24)as f32/255.);dotisle_render::material_symbols::paint(&mut self.canvas,name,r.x,r.y,r.w,ink);self.canvas.pop_layer();
    }
    fn m3(&mut self,s:&Scene<'_>)->dotisle_domain::monet::Scheme{
        let mut c=self.dynamic_resolved.map(|r|r.roles.ui()).unwrap_or_else(||dotisle_domain::dynamic_color::roles(s.dynamic_custom_seed,true,false,s.dynamic_high_contrast).ui());
        if !s.expanded_cover_background{
            c.primary=s.component_color&0xffffff;
            c.on_primary=if crate::cover_color::contrast(c.primary,0xffffff)>=crate::cover_color::contrast(c.primary,0){0xffffff}else{0};
        }
        c
    }
    fn m3_button(&mut self,id:i32,r:Rect,label:&str,s:&Scene<'_>,primary:bool){
        use dotisle_render::tokens::cos17;
        let vr_r = Self::cos17_pressed_rect(r, s.pressed == id);
        let radius=(vr_r.h/2.).min(18.);
        if primary{
            // ColorOS 17 实心 OPPO 蓝主控药丸（#1F6BFF + 纯白字，无硬白边框）
            let bg = if s.pressed==id { cos17::OPPO_BLUE_PRESSED } else if s.hover==id { cos17::OPPO_BLUE_HOVER } else { cos17::OPPO_BLUE };
            self.fill(vr_r,radius,bg);
            self.text_at(label,Rect::new(vr_r.x+8.,vr_r.y,vr_r.w-16.,vr_r.h),12.5,600,cos17::TEXT_PRIMARY,0.5);
        }else{
            // ColorOS 17 中性磨砂次级药丸（rgba(255,255,255,0.16)）
            let bg = if s.pressed==id { cos17::BTN_NEUTRAL_PRESSED } else if s.hover==id { cos17::BTN_NEUTRAL_HOVER } else { cos17::BTN_NEUTRAL_BG };
            self.fill(vr_r,radius,bg);
            self.text_at(label,Rect::new(vr_r.x+8.,vr_r.y,vr_r.w-16.,vr_r.h),12.,500,cos17::TEXT_PRIMARY,0.5);
        }
    }
    fn activity_close_button(&mut self,s:&Scene<'_>,id:i32,r:Rect){
        self.a1_close_button(s, id, r);
    }
    fn expressive_tools(&mut self,s:&Scene<'_>,p:&crate::activities::Panel){
        match p.kind {
            1 => self.a1_timer_expanded(s, p),
            2 => self.a1_todo_expanded(s, p),
            3 => self.a1_update_expanded(s, p),
            4 => self.a1_plugin_expanded(s, p),
            _ => self.a1_resident_expanded(s),
        }
    }

}
