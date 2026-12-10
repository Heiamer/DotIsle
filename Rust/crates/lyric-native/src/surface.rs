//! Shared material geometry for expanded cards, notification banners and system hints.
use crate::{cover_color::{self,CoverPalette},motion::blend,renderer::Material};

#[derive(Clone,Copy)]
pub struct Surface{
    /// Material of the expanded card.
    pub material:Material,
    /// Material of the collapsed strip. Kept separate so the classic capsule can be
    /// acrylic (or classic, or glass) independently of what the card opens into.
    pub compact:Material,
    pub reveal:f64,pub overlay:f64,
    pub mini:bool,pub transparent:bool,pub cover_background:bool,pub compact_cover_background:bool,pub cover_overlay:bool,
    /// Frosted artwork layer for acrylic, per surface: frost strength and layer opacity in
    /// percent. The card and the collapsed strip keep independent pairs; the strip defaults to
    /// zero so the island body looks unchanged until the sliders are moved.
    pub card_frost:f64,pub card_opacity:f64,pub capsule_frost:f64,pub capsule_opacity:f64,
    /// Windows high-contrast setting for this paint. Popup entry points read it
    /// through `popup_shell` so every route falls back together instead of each
    /// host re-deciding the material gate on its own.
    pub high_contrast:bool,
}
/// `amount` is the live expansion progress: 0 collapsed, 1 fully expanded.
pub struct Paint{pub top:u32,pub bottom:u32,pub reflection:f64,pub frost:f64,pub amount:f64,pub cover_alpha:f64,pub cover_blur:f64,pub tint:f64,pub light_field:f64}
impl Surface{
    pub fn expanded(material:Material,cover_background:bool)->Self{
        Self{material,compact:material,cover_background,compact_cover_background:false,cover_overlay:true,reveal:1.,overlay:0.,mini:false,transparent:false,card_frost:0.,card_opacity:0.,capsule_frost:0.,capsule_opacity:0.,high_contrast:false}
    }
    pub fn with_high_contrast(mut self, high_contrast: bool) -> Self {
        self.high_contrast = high_contrast;
        self
    }
    /// A2 material gate shared by the island scene, the bottom OSD host and the
    /// taskbar-mode top popup host. Only the smoked crystal (玄墨水晶) shell
    /// applies; LightField and classic acrylic keep their restored 5.5.2
    /// shading, and high contrast keeps the platform accessibility fallback.
    pub fn popup_shell(self) -> bool {
        self.material == Material::SmokedCrystal && !self.high_contrast
    }
    pub fn paint(self,palette:CoverPalette)->Paint{
        // A transient hint can appear while the music card is collapsed. Its own reveal,
        // rather than the music card's reveal, must bring in the selected expanded material.
        let amount=blend(self.reveal,0.05,0.92).max(self.overlay.clamp(0.,1.));
        // The strip is painted from `compact` and hands over to `material` as it opens,
        // so both ends stay exact while everything in between is a plain blend.
        let compact_alpha=match self.compact{
            Material::LightField=>if self.mini{164.}else{214.},
            _ if self.transparent=>245.,
            _=>255.,
        };
        let expanded_alpha=match self.material{
            Material::LightField=>228.,
            _ if self.transparent=>245.,
            _=>255.,
        };
        let alpha=((compact_alpha+(expanded_alpha-compact_alpha)*amount).round()as u32)<<24;
        // 烟熏水晶（ColorOS 17 Dark Smoked Crystal）：严格零蓝紫底色染色，仅使用纯黑到中性深炭灰。
        let light_field=((if self.compact==Material::LightField{1.-amount}else{0.})+(if self.material==Material::LightField{amount}else{0.})).clamp(0.,1.);
        let raw_tint=(if self.cover_background{amount}else{0.})+(if self.compact_cover_background{1.-amount}else{0.});
        let tint=raw_tint;
        let lf_top=cover_color::mix(0x000000,palette.background,raw_tint*0.18);
        let lf_bottom=cover_color::mix(0x101012,palette.background,raw_tint*0.26);
        let top=cover_color::mix(cover_color::mix(0x040406,palette.background,tint*0.22),lf_top,light_field);
        let bottom=cover_color::mix(cover_color::mix(0x101012,palette.background,tint*0.28),lf_bottom,light_field);
        let has_glass=|m:Material|m==Material::LightField;
        let reflection=(if has_glass(self.compact){1.-amount}else{0.})+(if has_glass(self.material){amount}else{0.});
        // 玄墨水晶与经典亚克力保持高对比纯净微霜，不发灰发白；曜光玻璃轻一档。
        let frost=match self.material{Material::LightField=>amount*0.36,_=>amount}
            +(if self.compact==Material::LightField{(1.-amount)*0.22}else{1.-amount});
        // 封面磨砂叠层同时开放给亚克力、曜光玻璃与玄墨水晶
        let card=match self.material{Material::LightField=>amount*0.78,_=>amount};
        let strip=match self.compact{Material::LightField=>(1.-amount)*0.72,_=>1.-amount};
        let weight=(card+strip).max(1e-6);
        // Artwork is independent from Monet tint. The capsule still obeys its own opt-in.
        let cover_alpha=((if self.cover_overlay{card*self.card_opacity}else{0.})
            +(if self.compact_cover_background{strip*self.capsule_opacity}else{0.}))/100.;
        let strength=((card*self.card_frost+strip*self.capsule_frost)/weight/100.).clamp(0.,1.);
        // 遵循 ColorOS 17 铁律：模糊半径上限锁定 20px（严禁 > 28px 糊成死灰）。
        let cover_blur=20.*strength.powf(1.25);
        Paint{top:alpha|top,bottom:alpha|bottom,reflection,frost,amount,cover_alpha:cover_alpha.clamp(0.,1.),cover_blur,tint,light_field}
    }
}

#[cfg(test)]mod tests{
    use super::*;
    #[test]fn hints_use_the_same_material_as_the_expanded_card_even_when_music_is_collapsed(){
        for mini in [false,true]{for material in [Material::SmokedCrystal,Material::LightField,Material::AcrylicClassic]{
            let expanded=Surface::expanded(material,true).paint(CoverPalette::default());
            let hint=Surface{mini,reveal:0.,overlay:1.,compact:Material::SmokedCrystal,..Surface::expanded(material,true)}.paint(CoverPalette::default());
            assert_eq!((hint.top,hint.bottom,hint.frost,hint.reflection),(expanded.top,expanded.bottom,expanded.frost,expanded.reflection));
        }}
    }
    #[test]fn switching_expanded_material_does_not_change_the_collapsed_strip(){
        for mini in [false,true]{for compact in [Material::SmokedCrystal,Material::LightField,Material::AcrylicClassic]{
            let surfaces=[Material::SmokedCrystal,Material::LightField,Material::AcrylicClassic].map(|material|Surface{material,compact,mini,reveal:0.,..Surface::expanded(material,true)}.paint(CoverPalette::default()));
            for surface in &surfaces[1..]{assert_eq!((surface.top,surface.bottom,surface.frost),(surfaces[0].top,surfaces[0].bottom,surfaces[0].frost));}
        }}
    }
    #[test]fn an_acrylic_strip_reads_like_the_acrylic_card(){
        // The collapsed strip must borrow the expanded card's acrylic treatment, not invent
        // a second look: same opaque plane, same full-strength frost, no glass reflection.
        let strip=Surface{compact:Material::SmokedCrystal,reveal:0.,..Surface::expanded(Material::SmokedCrystal,false)}.paint(CoverPalette::default());
        let card=Surface::expanded(Material::SmokedCrystal,false).paint(CoverPalette::default());
        
        assert_eq!(strip.frost,card.frost);
        assert!(strip.frost>0.);
        assert_eq!((strip.top,strip.bottom,strip.reflection),(card.top,card.bottom,card.reflection));
    }
    #[test]fn acrylic_artwork_layer_respects_its_independent_switches(){
        let card=Surface{card_frost:40.,card_opacity:60.,capsule_frost:40.,capsule_opacity:0.,..Surface::expanded(Material::SmokedCrystal,true)};
        let full=card.paint(CoverPalette::default());
        assert!((full.cover_alpha-0.6).abs()<0.01);
        assert!(full.cover_blur>0.&&full.cover_blur<30.);
        // The collapsed strip keeps its own pair, so the default 0% leaves it exactly as it was.
        let strip=Surface{reveal:0.,..card}.paint(CoverPalette::default());
        assert!(strip.cover_alpha<0.05);
        // Turning off Monet must retain the independently enabled lyric artwork layer.
        let monet_off=Surface{cover_background:false,..card}.paint(CoverPalette::default());
        assert_eq!(monet_off.cover_alpha,full.cover_alpha);
        assert_eq!(Surface{cover_overlay:false,..card}.paint(CoverPalette::default()).cover_alpha,0.);
    }
}

#[cfg(test)]mod independent_appearance_tests{
    use super::*;
    fn surface()->Surface{Surface{card_frost:40.,card_opacity:60.,capsule_frost:40.,capsule_opacity:80.,..Surface::expanded(Material::SmokedCrystal,true)}}
    #[test]fn card_preferences_cannot_recolour_or_overlay_a_disabled_capsule(){
        let palette=CoverPalette{background:0x662233,accent:0xffaabb};
        for mini in [false,true]{for cover_background in [false,true]{for cover_overlay in [false,true]{
            let paint=Surface{mini,reveal:0.,cover_background,cover_overlay,compact_cover_background:false,..surface()}.paint(palette);
            assert_eq!(paint.tint,0.);assert_eq!(paint.cover_alpha,0.);assert_eq!(paint.top&0xffffff,0x040406);
        }}}
    }
    #[test]fn capsule_preferences_cannot_change_expanded_music(){
        let palette=CoverPalette{background:0x662233,accent:0xffaabb};
        let card=surface().paint(palette);
        let changed=Surface{compact_cover_background:true,capsule_frost:100.,capsule_opacity:100.,..surface()}.paint(palette);
        assert_eq!((card.top,card.bottom,card.cover_alpha,card.cover_blur),(changed.top,changed.bottom,changed.cover_alpha,changed.cover_blur));
    }
    #[test]fn overlay_and_monet_can_be_toggled_in_every_combination(){
        let palette=CoverPalette{background:0x662233,accent:0xffaabb};
        for tint in [false,true]{for overlay in [false,true]{
            let paint=Surface{cover_background:tint,cover_overlay:overlay,..surface()}.paint(palette);
            assert_eq!(paint.tint,if tint{1.}else{0.});assert_eq!(paint.cover_alpha,if overlay{0.6}else{0.});
        }}
    }
    #[test]fn acrylic_controls_have_distinct_endpoints_and_a_monotonic_range(){
        let palette=CoverPalette::default();let mut previous=-1.;
        for frost in [0.,10.,20.,40.,60.,80.,100.]{
            let paint=Surface{card_frost:frost,..surface()}.paint(palette);
            assert!(paint.cover_blur>previous);previous=paint.cover_blur;
        }
        assert_eq!(Surface{card_frost:0.,card_opacity:0.,..surface()}.paint(palette).cover_alpha,0.);
        assert_eq!(Surface{card_frost:100.,card_opacity:100.,..surface()}.paint(palette).cover_alpha,1.);
        let mid=Surface{reveal:0.5,compact_cover_background:true,..surface()}.paint(palette);
        assert!(mid.cover_alpha>=0.6&&mid.cover_alpha<=0.8&&mid.cover_blur.is_finite());
    }
    #[test]fn light_field_glass_supports_cover_background_and_overlay(){
        let lf=Surface{card_frost:80.,card_opacity:100.,capsule_frost:80.,capsule_opacity:100.,compact_cover_background:true,cover_overlay:true,..Surface::expanded(Material::LightField,true)};
        let red=lf.paint(CoverPalette{background:0xd92626,accent:0xff9999});
        let blue=lf.paint(CoverPalette{background:0x1b4fd9,accent:0x99ccff});
        assert_eq!(red.light_field,1.);
        assert_eq!(red.tint,1.);
        assert!(red.cover_alpha>0.7);
        assert_ne!(red.top,blue.top);
        assert_ne!(red.bottom,blue.bottom);
        assert!(red.reflection>0.&&red.frost>0.);
        let neutral=Surface{cover_background:false,cover_overlay:false,..lf};
        assert_eq!(neutral.paint(CoverPalette{background:0xd92626,accent:0xff9999}).top,neutral.paint(CoverPalette{background:0x1b4fd9,accent:0x99ccff}).top);
    }
    #[test]fn only_smoked_crystal_owns_the_popup_shell_and_all_three_materials_stay_distinct(){
        for material in [Material::SmokedCrystal,Material::LightField,Material::AcrylicClassic]{
            assert_eq!(Surface::expanded(material,false).popup_shell(),material==Material::SmokedCrystal);
            assert!(!Surface::expanded(material,false).with_high_contrast(true).popup_shell());
        }
        let lf=Surface::expanded(Material::LightField,true).paint(CoverPalette::default());
        let smoked=Surface::expanded(Material::SmokedCrystal,true).paint(CoverPalette::default());
        let acrylic=Surface::expanded(Material::AcrylicClassic,true).paint(CoverPalette::default());
        assert!(lf.light_field>0.99&&lf.reflection>0.);
        assert_eq!((smoked.light_field,acrylic.light_field),(0.,0.));
        // 玄墨水晶与经典亚克力共享同一块不透明底板参数，外壳差异由渲染管线决定。
        assert_eq!((smoked.top,smoked.bottom),(acrylic.top,acrylic.bottom));
    }
}
