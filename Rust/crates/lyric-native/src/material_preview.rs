//! Deterministic screenshots of the shared painter, including every system-hint state.
use std::path::Path;
use serde_json::{json,Value};
use crate::{App,renderer::{Renderer,Material},layout::Rect,motion::Frame,osd::{Hint,Kind},surface::Surface};

unsafe fn save(r:&Renderer,dir:&Path,name:String,shape:Rect,rows:&mut Vec<Value>)->Result<(),Box<dyn std::error::Error>>{
    r.snapshot(&dir.join(&name))?;
    let scale=r.dpi as f64/96.;
    rows.push(json!({"file":name,"sample":[((shape.x+10.)*scale).round()as u32,((shape.y+shape.h/2.)*scale).round()as u32],"bounds":shape}));Ok(())
}
fn pixel_hash(path:&Path)->Result<u64,Box<dyn std::error::Error>>{
    let rgba=image::open(path)?.to_rgba8();
    let mut hash=0xcbf29ce484222325u64;
    for byte in rgba.as_raw(){hash^=u64::from(*byte);hash=hash.wrapping_mul(0x100000001b3);}
    Ok(hash)
}

fn pixel_diff_ratio(a:&Path,b:&Path)->Result<f64,Box<dyn std::error::Error>>{
    let a=image::open(a)?.to_rgba8();let b=image::open(b)?.to_rgba8();
    if a.dimensions()!=b.dimensions(){return Ok(1.)}
    let total=(a.width()*a.height()).max(1) as f64;
    let mut changed=0u32;
    for (pa,pb) in a.pixels().zip(b.pixels()){
        if pa.0[..3]!=pb.0[..3]{changed+=1;}
    }
    Ok(f64::from(changed)/total)
}

/// 三种灵动岛/卡片材质的像素级对比证据。每个材质分别渲染收起胶囊、
/// 展开音乐卡和弹窗；输出 PNG + 像素哈希 + 两两差异比例。任意两种材质
/// 在同一表面上的哈希相同即视为失败，避免只靠肉眼判断“看起来不同”。
pub unsafe fn island_materials(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;
    a.opacity=1.;
    a.frame=Frame::expanded();
    a.expanded=true;
    a.selected="music".into();
    a.panel=None;
    a.lyric="晚风轻轻掠过玻璃海面".into();
    a.settings["IslandSizeMode"]=json!("Classic");
    a.settings["MusicExpandedLayout"]=json!("SideBySide");
    a.settings["CoverBackground"]=json!(false);
    a.settings["ExpandedCoverOverlay"]=json!(false);
    a.settings["ExpandedMonetEnabled"]=json!(false);
    a.settings["LyricColorFromCover"]=json!(false);
    a.music_mix=0.0;
    a.music_controls.snap(1.0);
    a.snapshot=json!({
        "isPlaying":true,
        "track":{"title":"光屿漫步 · Prism","artist":"DotIsle Acoustic Lab","durationSeconds":248.0,"sourceApp":"Netease"}
    });
    let mut r=a.renderer.take().ok_or("missing material preview renderer")?;
    r.set_cover(Some(&std::fs::read(a.base.join("Assets/DemoCover.png"))?))?;
    let notice=crate::notifications::Notice::example(&a.base);
    r.set_notification_icon(notice.icon.as_deref())?;
    a.layout.card.w=lyric_core::island_layout::CARD_WIDTH;
    a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
    a.layout.card.h=a.card_height();
    let materials=[
        ("SmokedCrystal",Material::SmokedCrystal),
        ("LightField",Material::LightField),
        ("AcrylicClassic",Material::AcrylicClassic),
    ];
    let mut files:Vec<(String,String)> = vec![];
    for (label,material) in materials {
        let key=label;
        for setting in ["ClassicCapsuleMaterial","IslandMaterial","MiniMaterial","MiniExpandedMaterial","PopupMaterial"]{
            a.settings[setting]=json!(key);
        }
        // 1. 收起态经典胶囊
        a.frame=Frame::hidden(a.options());
        a.layout.set_compact(260.,crate::compact::collapsed_height(false));
        let mut capsule=a.scene();
        capsule.classic_capsule=material;
        capsule.mini_capsule=material;
        capsule.material=material;
        capsule.cover_age_ms=1000.;
        capsule.lyric_age_ms=1000.;
        capsule.animate=false;
        r.render(&capsule,false)?;
        let capsule_file=format!("capsule-{key}.png");
        r.snapshot(&dir.join(&capsule_file))?;
        files.push((format!("capsule:{key}"),capsule_file));

        // 2. 展开音乐卡（Classic / Mini 共用同一材质键）
        a.frame=Frame::expanded();
        a.layout.card.w=lyric_core::island_layout::CARD_WIDTH;
        a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
        a.layout.card.h=a.card_height();
        let mut card=a.scene();
        card.material=material;
        card.classic_capsule=material;
        card.mini_capsule=material;
        card.cover_age_ms=1000.;
        card.lyric_age_ms=1000.;
        card.animate=false;
        r.render(&card,false)?;
        let card_file=format!("card-music-{key}.png");
        r.snapshot(&dir.join(&card_file))?;
        files.push((format!("card:{key}"),card_file));

        // 3. 弹窗与提醒（使用独立的 PopupMaterial 键）
        a.frame=Frame::hidden(a.options());
        let popup=Rect::new((a.layout.host.w-440.)/2.,42.,440.,90.);
        let mut scene=a.scene();
        scene.notification=Some(&notice);
        scene.notification_rect=popup;
        scene.notification_radius=24.;
        scene.notification_mix=1.;
        scene.popup_material=material;
        scene.classic_capsule=material;
        scene.mini_capsule=material;
        scene.material=material;
        scene.cover_age_ms=1000.;
        scene.animate=false;
        r.render(&scene,false)?;
        let popup_file=format!("popup-{key}.png");
        r.snapshot(&dir.join(&popup_file))?;
        files.push((format!("popup:{key}"),popup_file));
    }
    a.renderer=Some(r);

    let analysis:Result<(),Box<dyn std::error::Error>>=(||{
        let _=std::fs::write(dir.join("island-materials-step.txt"),"hash");
        let mut hashes=std::collections::BTreeMap::new();
        for (surface,file) in &files{
            let path=dir.join(file);
            hashes.insert(format!("{surface}:{file}"),pixel_hash(&path).map_err(|e|format!("hash {}: {e}",path.display()))?);
        }
        let _=std::fs::write(dir.join("island-materials-step.txt"),"compare");
        let mut comparisons=Vec::new();
        let mut failed=Vec::new();
        for surface in ["capsule","card","popup"]{
            let file_name=|key:&str|if surface=="card"{format!("card-music-{key}.png")}else{format!("{surface}-{key}.png")};
            for (i,(left_key,_)) in materials.iter().enumerate(){
                for (right_key,_) in materials.iter().skip(i+1){
                    let left=dir.join(file_name(left_key));
                    let right=dir.join(file_name(right_key));
                    let left_hash=pixel_hash(&left).map_err(|e|format!("hash {}: {e}",left.display()))?;
                    let right_hash=pixel_hash(&right).map_err(|e|format!("hash {}: {e}",right.display()))?;
                    let diff=pixel_diff_ratio(&left,&right).map_err(|e|format!("diff {} vs {}: {e}",left.display(),right.display()))?;
                    if left_hash==right_hash{failed.push(format!("{surface}/{left_key}=={right_key}"));}
                    comparisons.push(json!({
                        "surface":surface,"left":left_key,"right":right_key,
                        "leftHash":format!("{left_hash:016x}"),"rightHash":format!("{right_hash:016x}"),
                        "diffRatio":(diff*10000.).round()/10000.
                    }));
                }
            }
        }
        let report=json!({
            "images":files.iter().map(|(_,file)|file).collect::<Vec<_>>(),
            "hashes":hashes,
            "comparisons":comparisons,
            "materials":[{"key":"SmokedCrystal","name":"玄墨水晶"},{"key":"LightField","name":"耀光玻璃"},{"key":"AcrylicClassic","name":"亚克力"}]
        });
        let _=std::fs::write(dir.join("island-materials-step.txt"),"report");
        std::fs::write(dir.join("island-materials.json"),serde_json::to_vec_pretty(&report)?)?;
        if !failed.is_empty(){return Err(format!("material renders are pixel-identical: {}",failed.join(", ")).into());}
        Ok(())
    })();
    if let Err(e)=&analysis{let _=std::fs::write(dir.join("island-materials-error.txt"),e.to_string());}
    analysis
}

pub unsafe fn surfaces(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;a.opacity=1.;a.lyric="晚风轻轻，音乐刚好".into();
    let mut r=a.renderer.take().unwrap();r.set_cover(Some(&std::fs::read(a.base.join("Assets/DemoCover.png"))?))?;
    let palette=r.preview_palette();let mut rows=vec![];
    for mini in [false,true]{
        a.settings["IslandSizeMode"]=json!(if mini{"Mini"}else{"Classic"});
        a.settings["MiniMaterial"]=json!("Acrylic");a.settings["ClassicCapsuleMaterial"]=json!("Acrylic");
        a.layout.card.w=if mini{420.}else{400.};a.layout.card.h=if mini{120.}else{220.};a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
        for (label,material) in [("SmokedCrystal",Material::SmokedCrystal),("LightField",Material::LightField),("AcrylicClassic",Material::AcrylicClassic)]{
            a.settings["IslandMaterial"]=json!(label);a.settings["MiniExpandedMaterial"]=json!(label);a.frame=Frame::expanded();
            let prefix=format!("{}-{label}",if mini{"mini"}else{"classic"});
            let mut scene=a.scene();scene.lyric_age_ms=1000.;r.render(&scene,false)?;save(&r,dir,format!("{prefix}-card.png"),a.layout.card,&mut rows)?;
            a.frame=Frame::hidden(a.options());
            let notice=crate::notifications::Notice::example(&a.base);r.set_notification_icon(notice.icon.as_deref())?;
            let notification=Rect::new((a.layout.host.w-440.)/2.,42.,440.,90.);
            let mut scene=a.scene();scene.notification=Some(&notice);scene.notification_rect=notification;scene.notification_radius=24.;scene.notification_mix=1.;
            r.render(&scene,false)?;save(&r,dir,format!("{prefix}-notification.png"),notification,&mut rows)?;
            for kind in [Kind::Caps,Kind::Num,Kind::Mic,Kind::Touchpad]{for on in [false,true]{
                let notice=Hint{kind,on}.notice();let hint=Rect::new((a.layout.host.w-240.)/2.,42.,240.,44.);
                let mut scene=a.scene();scene.osd=Some(&notice);scene.osd_rect=hint;scene.osd_radius=22.;scene.osd_mix=1.;
                r.render(&scene,false)?;save(&r,dir,format!("{prefix}-island-{}-{on}.png",kind.key()),hint,&mut rows)?;
                r.render_bottom_osd(&notice,1.,0.,Surface::expanded(material,true),false)?;
                save(&r,dir,format!("{prefix}-bottom-{}-{on}.png",kind.key()),Rect::new(16.,12.,240.,44.),&mut rows)?;
            }}
        }
    }
    std::fs::write(dir.join("surfaces.json"),serde_json::to_vec_pretty(&json!({"background":format!("#{:06X}",palette.0),"images":rows}))?)?;Ok(())
}

pub unsafe fn cover_radii(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;a.opacity=1.;a.frame=Frame::expanded();a.lyric="晚风轻轻，音乐刚好".into();
    let mut r=a.renderer.take().unwrap();let cover=std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    r.set_cover(Some(&cover))?;std::thread::sleep(std::time::Duration::from_millis(300));r.set_cover(Some(&cover))?;let mut rows=vec![];
    for mini in [false,true]{for radius in [8.,16.,30.,48.]{
        a.settings["IslandSizeMode"]=json!(if mini{"Mini"}else{"Classic"});a.settings["IslandMaterial"]=json!("Glass");a.settings["MiniExpandedMaterial"]=json!("Glass");a.settings["Motion"]["Radius"]=json!(radius);
        a.layout.card.w=if mini{420.}else{400.};a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
        for layout in 0..if mini{1}else{4}{
            a.music_mix=layout as f64;a.layout.card.h=if mini{120.}else{crate::layout::music_height(layout as f64,12.5)};
            let cover=if mini{Rect::new(20.,8.,40.,40.)}else{crate::layout::music_geometry(400.,crate::layout::MusicLayout::SideBySide,layout as f64,r.dpi as f64/96.,12.5).cover};
            for age in [0.,70.,280.]{
                let file=format!("{}-layout-{layout}-radius-{radius:.0}-age-{age:.0}.png",if mini{"mini"}else{"classic"});
                let mut scene=a.scene();scene.cover_age_ms=age;scene.lyric_age_ms=1000.;r.render(&scene,false)?;r.snapshot(&dir.join(&file))?;
                let scale=r.dpi as f64/96.;rows.push(json!({"file":file,"mini":mini,"layout":layout,"radius":radius,"coverRadius":crate::layout::cover_corner_radius(radius,cover.w,cover.h),"age":age,"cover":[(a.layout.card.x+cover.x)*scale,(a.layout.card.y+cover.y)*scale,cover.w*scale,cover.h*scale],"scale":scale}));
            }
        }
    }}std::fs::write(dir.join("cover-radii.json"),serde_json::to_vec_pretty(&json!({"images":rows}))?)?;Ok(())
}

/// 导出 9 张 曜光视效（Lumen Glass）+ 3 套重制桌面展开布局 144 DPI GPU 真机截图
pub unsafe fn lightfield(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;
    a.opacity=1.;
    a.lyric="晚风轻轻掠过玻璃海面".into();
    a.settings["IslandMaterial"]=json!("LightField");
    a.settings["ClassicCapsuleMaterial"]=json!("LightField");
    a.settings["MiniMaterial"]=json!("LightField");
    a.settings["MiniExpandedMaterial"]=json!("LightField");
    a.settings["MusicExpandedLayout"]=json!("SideBySide");
    a.settings["ExpandedCoverOverlay"]=json!(false);
    a.settings["ExpandedMonetEnabled"]=json!(false);
    a.settings["CoverBackground"]=json!(false);
    a.settings["LyricColorFromCover"]=json!(false);
    a.settings["ExpandedTextColor"]=json!("#FFFFFF");
    a.settings["ExpandedComponentColor"]=json!("#FFFFFF");
    a.settings["LyricProgressColor"]=json!("#DDF6FF");
    a.music_mix=0.0;
    a.music_controls.snap(1.);
    a.snapshot=json!({
        "isPlaying":true,
        "track":{
            "title":"光屿漫步 · Prism",
            "artist":"DotIsle Acoustic Lab",
            "durationSeconds":248.0,
            "sourceApp":"Netease"
        }
    });
    let mut r=a.renderer.take().unwrap();
    let cover=std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    r.set_cover(Some(&cover))?;
    let mut files=vec![];

    fn configure_scene(a:&App,layout:crate::layout::MusicLayout,mix:f64,time_ms:f64,cover_age:f64,progress:f64)->crate::renderer::Scene<'_>{
        let mut s=a.scene();
        s.has_track=true;
        s.playing=true;
        s.favorite_enabled=true;
        s.title="光屿漫步 · Prism";
        s.artist="DotIsle Acoustic Lab";
        s.lyric="晚风轻轻掠过玻璃海面";
        s.secondary="Where glass meets fluid aurora light";
        s.highlight=0.46;
        s.progress=progress;
        s.elapsed=248.0*progress;
        s.duration=248.0;
        s.time_ms=time_ms;
        s.cover_age_ms=cover_age;
        s.track_age_ms=cover_age;
        s.lyric_age_ms=1000.;
        s.animate=true;
        s.music_layout=layout;
        s.music_mix=mix;
        s.activity_scales=[0.62,1.0,0.78];
        s.activity_opacity=1.0;
        s.controls_opacity=1.0;
        s
    }

    // 1. 经典收起态黑曜通透胶囊 + 4 柱纯净冰白声波
    a.settings["IslandSizeMode"]=json!("Classic");
    a.frame=Frame::hidden(a.options());
    let s1=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,600.,1000.,0.42);
    r.render(&s1,false)?;
    r.snapshot(&dir.join("01-capsule-lightfield.png"))?;
    files.push("01-capsule-lightfield.png");

    a.layout.card.w=420.;
    a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
    a.frame=Frame::expanded();

    // 2. 重制布局 1：「光屿画廊 (SideBySide)」+ 常态「追光」锥形彗尾进度条
    a.layout.card.h=crate::layout::music_height(0.0,12.5);
    let s2=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,1200.,1000.,0.42);
    r.render(&s2,false)?;
    r.snapshot(&dir.join("02-layout1-prism-stage.png"))?;
    files.push("02-layout1-prism-stage.png");

    // 3. 重制布局 2：「流光分栏 (Separated)」电影顶眉 + 全宽歌词剧场
    a.layout.card.h=crate::layout::music_height(1.0,12.5);
    let s3=configure_scene(a,crate::layout::MusicLayout::Separated,1.0,1200.,1000.,0.42);
    r.render(&s3,false)?;
    r.snapshot(&dir.join("03-layout2-cinema-split.png"))?;
    files.push("03-layout2-cinema-split.png");

    // 4. 重制布局 3：「星幕歌词 (LyricFocus)」极简中轴居中大歌词舞台
    a.layout.card.h=crate::layout::music_height(2.0,12.5);
    let s4=configure_scene(a,crate::layout::MusicLayout::LyricFocus,2.0,1200.,1000.,0.42);
    r.render(&s4,false)?;
    r.snapshot(&dir.join("04-layout3-lyric-stage.png"))?;
    files.push("04-layout3-lyric-stage.png");

    // 5. 实拍图二同款：滑动进度条「凝光液态玻璃圆镜 (Condensing Lens)」
    a.layout.card.h=crate::layout::music_height(0.0,12.5);
    let mut s5=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,2200.,1000.,0.54);
    s5.hover=10;
    s5.pressed=10;
    r.render(&s5,false)?;
    r.snapshot(&dir.join("05-anim-scrub-lens.png"))?;
    files.push("05-anim-scrub-lens.png");

    // 6. 切歌/切换封面瞬间：封面外缘纯白凝光脉冲 + 向全卡扩散的「凝光环」波纹
    let s6=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,1800.,240.,0.42);
    r.render(&s6,false)?;
    r.snapshot(&dir.join("06-anim-cover-ripple.png"))?;
    files.push("06-anim-cover-ripple.png");

    // 7. 中央通透聚光圆钮按压态凝光聚点 + 扩散光环
    let mut s7=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,2600.,1000.,0.50);
    s7.hover=4;
    s7.pressed=4;
    s7.feedback[4]=0.14;
    r.render(&s7,false)?;
    r.snapshot(&dir.join("07-anim-button-condense.png"))?;
    files.push("07-anim-button-condense.png");

    // 8. 迷你模式收起态细条
    a.settings["IslandSizeMode"]=json!("Mini");
    a.frame=Frame::hidden(a.options());
    let s8=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,1400.,1000.,0.35);
    r.render(&s8,false)?;
    r.snapshot(&dir.join("08-mini-strip-lightfield.png"))?;
    files.push("08-mini-strip-lightfield.png");

    // 9. 通知弹窗态凝光玻璃
    a.settings["IslandSizeMode"]=json!("Classic");
    a.frame=Frame::hidden(a.options());
    let notice=crate::notifications::Notice::example(&a.base);
    r.set_notification_icon(notice.icon.as_deref())?;
    let notification=Rect::new((a.layout.host.w-440.)/2.,42.,440.,90.);
    let mut s9=configure_scene(a,crate::layout::MusicLayout::SideBySide,0.0,1500.,1000.,0.42);
    s9.notification=Some(&notice);
    s9.notification_rect=notification;
    s9.notification_radius=24.;
    s9.notification_mix=1.;
    r.render(&s9,false)?;
    r.snapshot(&dir.join("09-notification-lightfield.png"))?;
    files.push("09-notification-lightfield.png");

    a.renderer=Some(r);
    std::fs::write(dir.join("lightfield.json"),serde_json::to_vec_pretty(&json!({"images":files}))?)?;
    Ok(())
}

/// 导出 5.2.0 全面升级实机 144 DPI GPU 验收截图（通知居中、氛围色场亚克力、专辑取色、重制番茄钟、滚动待办、任务栏模式）
pub unsafe fn upgrade(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;
    a.opacity=1.;
    a.lyric="晚风轻轻掠过玻璃海面".into();
    a.settings["IslandSizeMode"]=json!("Classic");
    a.settings["MusicExpandedLayout"]=json!("SideBySide");
    a.settings["ExpandedMonetEnabled"]=json!(true);
    a.settings["LyricColorFromCover"]=json!(true);
    a.settings["IslandColorSource"]=json!("Content");
    a.settings["IslandOpacity"]=json!(100.);
    a.settings["PopupMaterial"]=json!("Acrylic");
    a.music_mix=0.0;
    a.music_controls.snap(1.);
    a.snapshot=json!({"isPlaying":true,"track":{"title":"光屿漫步 · Prism","artist":"DotIsle Acoustic Lab","durationSeconds":248.0,"sourceApp":"Netease"}});
    let mut r=a.renderer.take().unwrap();
    let cover=std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    r.set_cover(Some(&cover))?;
    let mut files=vec![];

    let notice=crate::notifications::Notice::example(&a.base);
    r.set_notification_icon(notice.icon.as_deref())?;
    let make_color_cover=|r_c:u8,g_c:u8,b_c:u8|->Vec<u8>{
        let mut img=image::RgbaImage::new(64,64);
        for(x,y,px)in img.enumerate_pixels_mut(){
            let f=(x+y)as f32/128.;
            *px=image::Rgba([
                ((r_c as f32)*(0.75+0.25*f)).min(255.) as u8,
                ((g_c as f32)*(0.75+0.25*(1.-f))).min(255.) as u8,
                b_c,
                255,
            ]);
        }
        let mut buf=Vec::new();
        let _=img.write_to(&mut std::io::Cursor::new(&mut buf),image::ImageFormat::Png);
        buf
    };

    // 1. 默认亚克力弹窗 + 垂直居中通知
    a.frame=Frame::hidden(a.options());
    a.settings["PopupMaterial"]=json!("Acrylic");
    let n_rect=Rect::new((a.layout.host.w-440.)/2.,42.,440.,84.);
    let mut s1=a.scene();
    s1.notification=Some(&notice);s1.notification_rect=n_rect;s1.notification_radius=24.;s1.notification_mix=1.;
    r.render(&s1,false)?;r.snapshot(&dir.join("01-notice-acrylic-centered.png"))?;files.push("01-notice-acrylic-centered.png");

    // 2. 曜光玻璃弹窗 + 垂直居中通知
    a.settings["PopupMaterial"]=json!("LightField");
    let mut s2=a.scene();
    s2.notification=Some(&notice);s2.notification_rect=n_rect;s2.notification_radius=24.;s2.notification_mix=1.;
    r.render(&s2,false)?;r.snapshot(&dir.join("02-notice-lumen-centered.png"))?;files.push("02-notice-lumen-centered.png");

    // 3. 亚克力系统状态 OSD 垂直居中
    a.settings["PopupMaterial"]=json!("Acrylic");
    let osd_notice=crate::notifications::Notice{app_id:"LyricIsland.System.Caps".into(),app_name:"系统".into(),title:"大写锁定".into(),body:"已开启".into(),icon:None,source_id:None};
    let mut s3=a.scene();
    s3.osd=Some(&osd_notice);s3.osd_rect=Rect::new((a.layout.host.w-220.)/2.,24.,220.,44.);s3.osd_radius=22.;s3.osd_mix=1.;
    r.render(&s3,false)?;r.snapshot(&dir.join("03-osd-acrylic-centered.png"))?;files.push("03-osd-acrylic-centered.png");

    // 先无动画落定动态取色状态，再开启光效重绘，避免连拍切歌瞬间采样停留在上一首渐变途中
    let render_settled=|r:&mut Renderer,s:&mut crate::renderer::Scene<'_>|->Result<(),Box<dyn std::error::Error>>{
        let was=s.animate;
        s.animate=false;
        r.render(s,false)?;
        if was{
            s.animate=true;
            r.render(s,false)?;
        }
        Ok(())
    };

    // 4 & 5. 高级氛围色场亚克力 + 专辑取色对比（炽烈红 vs 蔚海蓝）
    a.layout.card.w=420.;a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
    a.layout.card.h=crate::layout::music_height(0.0,12.5);
    a.frame=Frame::expanded();
    a.settings["IslandMaterial"]=json!("Acrylic");
    a.settings["ExpandedCoverOverlay"]=json!(true);
    a.settings["AcrylicCardFrost"]=json!(50.);
    a.settings["AcrylicCardOpacity"]=json!(75.);
    let red_art=make_color_cover(226,48,58);
    r.set_cover(Some(&red_art))?;
    let mut s4=a.scene();
    s4.has_track=true;s4.playing=true;s4.favorite_enabled=true;
    s4.title="绯红落日 · Sunset";s4.artist="DotIsle Lab";s4.lyric="暮色把天空染成温柔珊瑚";s4.secondary="Sunset glows beneath frosted glass";
    s4.highlight=0.55;s4.progress=0.45;s4.elapsed=111.;s4.duration=248.;s4.controls_opacity=1.;s4.activity_scales=[0.6,0.95,0.7];s4.activity_opacity=1.;
    render_settled(&mut r,&mut s4)?;r.snapshot(&dir.join("04-acrylic-cover-red.png"))?;files.push("04-acrylic-cover-red.png");

    let blue_art=make_color_cover(34,116,236);
    r.set_cover(Some(&blue_art))?;
    let mut s5=a.scene();
    s5.has_track=true;s5.playing=true;s5.favorite_enabled=true;
    s5.title="深海星夜 · Ocean";s5.artist="DotIsle Lab";s5.lyric="静谧海风吹亮午夜星光";s5.secondary="Starlight drifting across deep blue";
    s5.highlight=0.62;s5.progress=0.52;s5.elapsed=128.;s5.duration=248.;s5.controls_opacity=1.;s5.activity_scales=[0.7,0.9,0.55];s5.activity_opacity=1.;
    render_settled(&mut r,&mut s5)?;r.snapshot(&dir.join("05-acrylic-cover-blue.png"))?;files.push("05-acrylic-cover-blue.png");

    // 6. 曜光玻璃开启专辑取色与封面磨砂叠层：兼容通透曜光纹理、封面氛围色场与晶莹底光
    a.settings["IslandMaterial"]=json!("LightField");
    a.settings["ExpandedCoverOverlay"]=json!(true);
    r.set_cover(Some(&red_art))?;
    let mut s6=a.scene();
    s6.has_track=true;s6.playing=true;s6.favorite_enabled=true;
    s6.title="绯红曜光 · Lumen";s6.artist="DotIsle Lab";s6.lyric="曜光之下点亮专辑流光";s6.secondary="Clean dark velvet glass with album accent";
    s6.highlight=0.58;s6.progress=0.48;s6.elapsed=119.;s6.duration=248.;s6.controls_opacity=1.;s6.activity_scales=[0.8,0.6,0.95];s6.activity_opacity=1.;
    render_settled(&mut r,&mut s6)?;r.snapshot(&dir.join("06-lumen-album-accent.png"))?;files.push("06-lumen-album-accent.png");
    a.settings["ExpandedCoverOverlay"]=json!(false);

    // 7. 灵动岛半透明设置效果（65%）
    r.set_cover(Some(&cover))?;
    a.settings["IslandOpacity"]=json!(65.);
    let mut s7=a.scene();
    s7.has_track=true;s7.playing=true;s7.favorite_enabled=true;
    s7.title="轻透微醺 · 65%";s7.artist="DotIsle Lab";s7.lyric="通透度独立随心调节";s7.secondary="Custom background translucency";
    s7.highlight=0.45;s7.progress=0.40;s7.elapsed=98.;s7.duration=248.;s7.controls_opacity=1.;s7.activity_scales=[0.6,1.0,0.75];s7.activity_opacity=1.;
    render_settled(&mut r,&mut s7)?;r.snapshot(&dir.join("07-island-opacity-65.png"))?;files.push("07-island-opacity-65.png");
    a.settings["IslandOpacity"]=json!(100.);

    // 8. 重制番茄钟极简曜光布局
    a.layout.card.h=220.;
    let timer_panel=crate::activities::Panel{
        kind:1,title:"深度专注 · 番茄钟".into(),value:"24:38".into(),subtitle:"第 2 / 4 轮 · 休息 5 分钟".into(),progress:0.42,running:true,
        timer:Some(crate::activities::TimerPresentation{label:"专注".into(),elapsed:"00:22".into(),footnote:"".into(),primary:"暂停".into(),expanded_value:"24:38".into(),indefinite:false,elapsed_ms:22_000}),
        ..Default::default()
    };
    let mut s8=a.scene();s8.panel=Some(&timer_panel);s8.controls_opacity=1.;
    render_settled(&mut r,&mut s8)?;r.snapshot(&dir.join("08-timer-pomodoro-redesign.png"))?;files.push("08-timer-pomodoro-redesign.png");

    // 9. 重制待办组件（去盒化无框行 + 滚至中段 + 悬浮滚动条）
    let todo_panel=crate::activities::Panel{
        kind:2,title:"待办清单".into(),value:"6 项待办".into(),subtitle:"支持滚轮滚动查看全部".into(),
        tasks:(0..6).map(|i|crate::activities::Task{
            id:format!("t-{i}"),title:format!("任务 {} · 打磨点屿 5.2.0 光学界面",i+1),detail:"今天 18:30 · 每天".into(),
            color:[0xFF57BFFF,0xFF9A8BEB,0xFFFF9EAD,0xFFEAB36A,0xFF6DD5B0,0xFFA7B8FF][i],snooze:false,
        }).collect(),
        ..Default::default()
    };
    a.todo_scroll=64.;
    let mut s9=a.scene();s9.panel=Some(&todo_panel);s9.controls_opacity=1.;s9.hover=1002;
    render_settled(&mut r,&mut s9)?;r.snapshot(&dir.join("09-todo-scrollable-redesign.png"))?;files.push("09-todo-scrollable-redesign.png");
    a.todo_scroll=0.;

    // 10, 10b, 10c & 11. 高颜值任务栏歌词条（透明融入实时逐字歌词 / 悬停切换控制钮 / 常驻时钟系统状态）+ 向上弹出复用大卡片
    a.layout.card.h=crate::layout::music_height(0.0,12.5);
    a.layout.set_compact(340.,38.);
    a.layout.configure_anchor(crate::layout::Anchor::TaskbarBottom,48.);
    a.layout.align_dock(190.,230.);
    r.resize((a.layout.host.w*a.scene().layout_scale).ceil() as u32,(a.layout.host.h*a.scene().layout_scale).ceil() as u32,r.dpi);

    a.frame=Frame::hidden(a.options());
    let mut s10=a.scene();
    s10.capsule_radius=10.0;
    s10.taskbar_transparent=true;s10.taskbar_light=false;s10.taskbar_hovered=false;
    s10.hover=-1;s10.pressed=0;
    s10.has_track=true;s10.playing=true;s10.title="光屿漫步 · Prism";s10.artist="DotIsle Acoustic Lab";
    s10.lyric="晚风轻轻掠过玻璃海面";s10.compact_secondary="Gentle breeze across the glass sea";
    s10.highlight=0.52;s10.progress=0.42;s10.activity_scales=[0.6,1.0,0.8];s10.activity_opacity=1.;
    render_settled(&mut r,&mut s10)?;r.snapshot(&dir.join("10-taskbar-widget-collapsed.png"))?;files.push("10-taskbar-widget-collapsed.png");

    for (name, center, light, transparent) in [
        ("10d-taskbar-top-transparent-left.png", 190., false, true),
        ("10e-taskbar-top-transparent-right.png", 310., true, true),
        ("10f-taskbar-top-pill-right.png", 310., true, false),
    ] {
        let mut top = s10;
        top.layout.configure_anchor(crate::layout::Anchor::TaskbarTop, 48.);
        top.layout.align_dock(center, 230.);
        top.layout.set_compact(340., 38.);
        top.taskbar_light = light;
        top.taskbar_transparent = transparent;
        render_settled(&mut r, &mut top)?;
        r.snapshot(&dir.join(name))?;
        files.push(name);
    }

    let mut s10b=s10;
    s10b.taskbar_hovered=true;s10b.hover=4;
    render_settled(&mut r,&mut s10b)?;r.snapshot(&dir.join("10b-taskbar-hover-controls.png"))?;files.push("10b-taskbar-hover-controls.png");

    let idle_res=crate::resident::View{
        page:crate::resident::Page::Time,
        label:"16:08".into(),
        clock:"16:08".into(),
        cpu:"12%".into(),
        memory:"42%".into(),
        ..Default::default()
    };
    let idle_panel=crate::activities::Panel{kind:crate::resident::KIND,..Default::default()};
    let mut s10c=a.scene();
    s10c.capsule_radius=10.0;
    s10c.taskbar_transparent=false;s10c.taskbar_light=false;s10c.taskbar_hovered=false;
    s10c.hover=-1;s10c.pressed=0;
    s10c.has_track=false;s10c.panel=Some(&idle_panel);s10c.resident=&idle_res;
    render_settled(&mut r,&mut s10c)?;r.snapshot(&dir.join("10c-taskbar-resident-idle.png"))?;files.push("10c-taskbar-resident-idle.png");

    a.frame=Frame::expanded();
    let mut s11=a.scene();
    s11.capsule_radius=10.0;
    s11.has_track=true;s11.playing=true;s11.favorite_enabled=true;s11.title="光屿漫步 · Prism";s11.artist="DotIsle Acoustic Lab";
    s11.lyric="晚风轻轻掠过玻璃海面";s11.secondary="自任务栏歌词条向上弹出并复用完整大卡片";
    s11.highlight=0.48;s11.progress=0.42;s11.controls_opacity=1.;s11.activity_scales=[0.6,1.0,0.8];s11.activity_opacity=1.;
    render_settled(&mut r,&mut s11)?;r.snapshot(&dir.join("11-taskbar-flyout-expanded.png"))?;files.push("11-taskbar-flyout-expanded.png");

    // 12. 任务栏模式下通知依然照常在屏幕正上方居中弹出（默认亚克力）
    let scale=r.dpi as f64/96.;
    r.resize((488.*scale).ceil() as u32,(146.*scale).ceil() as u32,r.dpi);
    r.render_top_popup(
        Some(&notice),
        None,
        None,
        Rect::new(24.,24.,440.,84.),
        24.,
        1.,
        crate::surface::Surface::expanded(crate::renderer::Material::SmokedCrystal,false),
        false,
    )?;
    r.snapshot(&dir.join("12-taskbar-mode-top-notice.png"))?;files.push("12-taskbar-mode-top-notice.png");

    // 13 & 14. 全新优化的岛周围三大光效（音乐极光呼吸、更新棱镜流光；设置中默认关闭）
    a.layout=crate::layout::Layout::new(260.);
    a.layout.configure_anchor(crate::layout::Anchor::Island,48.);
    let g_scale=r.dpi as f64/96.;
    r.resize((a.layout.host.w*g_scale).ceil() as u32,(a.layout.host.h*g_scale).ceil() as u32,r.dpi);
    a.frame=Frame::hidden(a.options());
    a.settings["IslandMaterial"]=json!("LightField");
    r.set_cover(Some(&cover))?;
    let mut s13=a.scene();
    s13.has_track=true;s13.playing=true;s13.lyric="晚风轻轻掠过玻璃海面";s13.activity_scales=[0.7,1.0,0.6];s13.activity_opacity=1.;
    s13.glow=crate::island_glow::Frame{kind:crate::island_glow::Kind::MusicBreath,strength:0.92,phase:1.1};
    render_settled(&mut r,&mut s13)?;r.snapshot(&dir.join("13-glow-music-aurora.png"))?;files.push("13-glow-music-aurora.png");

    let mut s14=s13;
    s14.glow=crate::island_glow::Frame{kind:crate::island_glow::Kind::Update,strength:0.95,phase:2.4};
    render_settled(&mut r,&mut s14)?;r.snapshot(&dir.join("14-glow-update-prism.png"))?;files.push("14-glow-update-prism.png");

    a.renderer=Some(r);
    std::fs::write(dir.join("upgrade.json"),serde_json::to_vec_pretty(&json!({"images":files}))?)?;
    Ok(())
}

/// Render one A3 review-03 microstrip/flyout state at 192 DPI (2 px/DIP),
/// matching the native 2x design boards for direct comparison.
unsafe fn a3_r03_shot(r:&mut Renderer,s:&mut crate::renderer::Scene<'_>,dir:&Path,name:&str)->Result<(),Box<dyn std::error::Error>>{
    s.layout_scale=2.;
    s.animate=false;
    r.render(s,false)?;
    r.snapshot(&dir.join(name))?;
    Ok(())
}
fn a3_r03_layout(a:&mut App,width:f64,anchor:crate::layout::Anchor,right:bool){
    a.settings["TaskbarWidth"] = json!(width);
    a.rebuild_layout();
    a.layout.configure_anchor(anchor, 48.);
    let center = if right { a.layout.host.w - 40. - width / 2. } else { 40. + width / 2. };
    a.layout.align_dock(center, center);
}
fn a3_r03_row(a:&App,name:&str,surface:&str,theme:&str,hovered:bool,anchor:&str,kind:&str)->Value{
    let l=a.layout;
    let gap=if l.anchors_bottom(){
        ((l.host.y+l.host.h-48.-(l.card.y+l.card.h))*1000.).round()/1000.
    }else{
        ((l.card.y-(l.host.y+48.))*1000.).round()/1000.
    };
    json!({
        "file":name,"kind":kind,"anchor":anchor,"surface":surface,"theme":theme,"hovered":hovered,
        "capsule_dip":l.capsule,"card_dip":l.card,"host_dip":l.host,
        "card_to_taskbar_top_dip":gap
    })
}
unsafe fn a3_r03_bank(r:&mut Renderer,name:&str,s:&mut crate::renderer::Scene<'_>,dir:&Path,surface:&str,theme:&str,hovered:bool,anchor:&str,a:&App,rows:&mut Vec<Value>)->Result<(),Box<dyn std::error::Error>>{
    a3_r03_shot(r,s,dir,name)?;
    rows.push(a3_r03_row(a,name,surface,theme,hovered,anchor,"microstrip"));
    Ok(())
}
/// A3 review 03: independent microstrip states at the same 2 px/DIP scale as
/// the `03/03b` boards, with the integrated A1 expanded flyout geometry.
pub unsafe fn a3_review03(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    use crate::layout::Anchor;
    std::fs::create_dir_all(dir)?;
    a.opacity=1.;
    a.settings["Animation"]=json!(false);
    a.settings["TaskbarModeEnabled"]=json!(true);
    a.settings["TaskbarAlwaysShow"]=json!(true);
    a.settings["TaskbarStyle"]=json!("Transparent");
    a.settings["IslandMaterial"]=json!("Acrylic");
    a.settings["MusicExpandedLayout"]=json!("SideBySide");
    a.settings["ExpandedMonetEnabled"]=json!(true);
    a.settings["IslandColorSource"]=json!("Content");
    a.settings["IslandOpacity"]=json!(100.);
    a.music_mix=0.;
    a.snapshot=json!({"isPlaying":true,"track":{"title":"夜曲","artist":"周杰伦","durationSeconds":248.0,"sourceApp":"Spotify"}});
    a.lyric="为你弹奏萧邦的夜曲".into();
    let mut r=a.renderer.take().unwrap();
    r.set_cover(Some(&std::fs::read(a.base.join("Assets/DemoCover.png"))?))?;
    let mut rows:Vec<Value>=vec![];
    let light_panel=crate::activities::Panel{kind:2,title:"下一项：18:00 健身".into(),value:"2 / 5 今日待办".into(),..Default::default()};
    let focus_panel=crate::activities::Panel{kind:1,title:"整理季度复盘 PPT · 番茄专注".into(),value:"18:42".into(),progress:378.0/1500.0,running:true,..Default::default()};
    let time_panel=crate::activities::Panel{kind:crate::resident::KIND,..Default::default()};
    let time_view=crate::resident::View{page:crate::resident::Page::Time,label:"14:15".into(),clock:"14:15".into(),cpu:"24%".into(),memory:"58%".into(),..Default::default()};
    let device_view=crate::resident::View{page:crate::resident::Page::Device(0),label:"AirPods Pro".into(),battery:"92%".into(),..Default::default()};

    fn music<'a>(a:&'a App,transparent:bool,light:bool,hovered:bool)->crate::renderer::Scene<'a>{
        let mut s=a.scene();
        s.layout_scale=2.;s.animate=false;
        s.taskbar_transparent=transparent;s.taskbar_light=light;s.taskbar_hovered=hovered;
        s.hover=if hovered{4}else{-1};s.pressed=0;
        s.has_track=true;s.playing=true;
        s.previous_context="一群嗜血的蚂蚁 被腐肉所吸引";
        s.lyric="为你弹奏萧邦的夜曲";
        s.secondary="纪念我死去的爱情";
        s.compact_secondary="夜曲 · 周杰伦";
        s.highlight=0.52;
        // P0-5：时间与进度使用同一数据源（0:42 / 4:08）
        s.elapsed=42.0;
        s.duration=248.0;
        s.progress=42.0/248.0;
        s.audio_device=Some("扬声器 (Realtek(R) Audio)");
        s.volume_level=Some(68);
        s.cover_opacity=1.;s.activity_scales=[0.6,1.0,0.8];s.activity_opacity=1.;
        s
    }
    for (surface,transparent,light,hovered,tag) in [
        ("transparent",true,false,false,"transparent-dark-rest"),
        ("transparent",true,false,true,"transparent-dark-hover"),
        ("pill",false,false,false,"pill-dark-rest"),
        ("pill",false,false,true,"pill-dark-hover"),
        ("transparent",true,true,false,"transparent-light-rest"),
        ("transparent",true,true,true,"transparent-light-hover"),
        ("pill",false,true,false,"pill-light-rest"),
        ("pill",false,true,true,"pill-light-hover"),
    ]{
        a3_r03_layout(a,340.,Anchor::TaskbarBottom,false);
        r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
        let name=format!("a3-r03-01-music-bottom-left-{tag}.png");
        let mut s=music(a,transparent,light,hovered);
        a3_r03_bank(&mut r,&name,&mut s,dir,surface,tag.split('-').nth(1).unwrap_or("dark"),hovered,"bottom",a,&mut rows)?;
    }
    for (surface,transparent,light,hovered,tag) in [
        ("transparent",true,false,false,"transparent-dark-rest"),
        ("pill",false,true,true,"pill-light-hover"),
    ]{
        a3_r03_layout(a,340.,Anchor::TaskbarBottom,true);
        r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
        let name=format!("a3-r03-02-music-bottom-right-{tag}.png");
        let mut s=music(a,transparent,light,hovered);
        a3_r03_bank(&mut r,&name,&mut s,dir,surface,if light{"light"}else{"dark"},hovered,"bottom",a,&mut rows)?;
    }
    for (surface,transparent,light,hovered,tag) in [
        ("transparent",true,false,false,"transparent-dark-rest"),
        ("pill",false,false,true,"pill-dark-hover"),
        ("transparent",true,true,false,"transparent-light-rest"),
        ("pill",false,true,true,"pill-light-hover"),
    ]{
        a3_r03_layout(a,340.,Anchor::TaskbarTop,false);
        r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
        let name=format!("a3-r03-03-music-top-left-{tag}.png");
        let mut s=music(a,transparent,light,hovered);
        a3_r03_bank(&mut r,&name,&mut s,dir,surface,if light{"light"}else{"dark"},hovered,"top",a,&mut rows)?;
    }
    for (panel_kind,_label,panel) in [("focus","focus",&focus_panel),("todo","todo",&light_panel)]{
        for (surface,transparent,light,tag) in [
            ("transparent",true,false,"transparent-dark"),
            ("pill",false,false,"pill-dark"),
            ("transparent",true,true,"transparent-light"),
            ("pill",false,true,"pill-light"),
        ]{
            a3_r03_layout(a,400.,Anchor::TaskbarBottom,false);
            r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
            let name=format!("a3-r03-04-{panel_kind}-{tag}.png");
            let mut s=a.scene();
            s.layout_scale=2.;s.animate=false;
            s.taskbar_transparent=transparent;s.taskbar_light=light;s.taskbar_hovered=false;s.hover=-1;s.pressed=0;
            s.has_track=false;s.playing=false;s.panel=Some(panel);
            a3_r03_bank(&mut r,&name,&mut s,dir,surface,if light{"light"}else{"dark"},false,"bottom",a,&mut rows)?;
        }
    }
    for (view_tag,panel,view) in [("time",&time_panel,&time_view),("device",&time_panel,&device_view)]{
        for (surface,transparent,light,tag) in [
            ("transparent",true,false,"transparent-dark"),
            ("pill",false,false,"pill-dark"),
            ("transparent",true,true,"transparent-light"),
            ("pill",false,true,"pill-light"),
        ]{
            a3_r03_layout(a,400.,Anchor::TaskbarBottom,false);
            r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
            let name=format!("a3-r03-05-resident-{view_tag}-{tag}.png");
            let mut s=a.scene();
            s.layout_scale=2.;s.animate=false;
            s.taskbar_transparent=transparent;s.taskbar_light=light;s.taskbar_hovered=false;s.hover=-1;s.pressed=0;
            s.has_track=false;s.playing=false;s.panel=Some(panel);s.resident=view;
            a3_r03_bank(&mut r,&name,&mut s,dir,surface,if light{"light"}else{"dark"},false,"bottom",a,&mut rows)?;
        }
    }

    for (anchor,label) in [(Anchor::TaskbarBottom,"bottom"),(Anchor::TaskbarTop,"top")]{
        a3_r03_layout(a,340.,anchor,false);
        r.resize((a.layout.host.w*2.).ceil() as u32,(a.layout.host.h*2.).ceil() as u32,192.);
        a.frame=Frame::expanded();
        let name=format!("a3-integrated-flyout-{label}.png");
        let mut s=a.scene();
        s.layout_scale=2.;s.animate=false;
        s.taskbar_transparent=false;s.taskbar_light=false;s.taskbar_hovered=false;s.hover=-1;s.pressed=0;
        s.has_track=true;s.playing=true;s.favorite_enabled=true;
        s.previous_context="一群嗜血的蚂蚁 被腐肉所吸引";
        s.lyric="为你弹奏萧邦的夜曲";
        s.secondary="纪念我死去的爱情";
        s.compact_secondary="夜曲 · 周杰伦";
        s.highlight=0.52;
        s.elapsed=42.0;
        s.duration=248.0;
        s.progress=42.0/248.0;
        s.audio_device=Some("扬声器 (Realtek(R) Audio)");
        s.volume_level=Some(68);
        s.controls_opacity=1.;
        s.activity_scales=[0.6,1.0,0.8];s.activity_opacity=1.;s.cover_opacity=1.;
        a3_r03_shot(&mut r,&mut s,dir,&name)?;
        rows.push(a3_r03_row(a,&name,"pill","dark",false,label,"flyout"));
    }
    std::fs::write(dir.join("a3-review03-geometry.json"),serde_json::to_vec_pretty(&json!({"dpi":192,"images":rows}))?)?;
    a.renderer=Some(r);
    Ok(())
}

/// 导出 10 张 液态玻璃（Liquid Glass）+ 动态取色系统 144 DPI GPU 实拍验收截图
pub unsafe fn acrylic_cover(a:&mut App,dir:&Path)->Result<(),Box<dyn std::error::Error>>{
    std::fs::create_dir_all(dir)?;
    a.opacity=1.;
    a.lyric="晚风轻轻掠过亚克力封面".into();
    a.settings["IslandSizeMode"]=json!("Classic");
    a.settings["MusicExpandedLayout"]=json!("SideBySide");
    a.settings["ClassicCapsuleMaterial"]=json!("AcrylicClassic");
    a.settings["IslandMaterial"]=json!("AcrylicClassic");
    a.settings["ExpandedCoverOverlay"]=json!(true);
    a.settings["ExpandedMonetEnabled"]=json!(true);
    a.settings["CoverBackground"]=json!(false);
    a.settings["LyricColorFromCover"]=json!(true);
    a.settings["IslandOpacity"]=json!(100.);
    a.music_mix=0.0;
    a.music_controls.snap(1.);
    a.snapshot=json!({"isPlaying":true,"track":{"title":"落日潮汐 · Acrylic Cover","artist":"DotIsle Acoustic Lab","durationSeconds":248.0,"sourceApp":"Netease"}});
    let mut r=a.renderer.take().unwrap();
    let cover=std::fs::read(a.base.join("Assets/DemoCover.png"))?;
    r.set_cover(Some(&cover))?;
    let mut files=vec![];

    let render_settled=|r:&mut Renderer,s:&mut crate::renderer::Scene<'_>|->Result<(),Box<dyn std::error::Error>>{
        let was=s.animate;
        s.animate=false;
        r.render(s,false)?;
        if was{
            s.animate=true;
            r.render(s,false)?;
        }
        Ok(())
    };
    fn make_scene(app:&App)->crate::renderer::Scene<'_>{
        let mut s=app.scene();
        s.has_track=true;
        s.playing=true;
        s.favorite_enabled=true;
        s.title="落日潮汐 · Acrylic Cover";
        s.artist="DotIsle Acoustic Lab";
        s.lyric="晚风轻轻掠过亚克力封面";
        s.secondary="Crisp to frosted album art under Acrylic";
        s.highlight=0.52;
        s.progress=0.44;
        s.elapsed=109.;
        s.duration=248.;
        s.time_ms=1200.;
        s.cover_age_ms=1000.;
        s.lyric_age_ms=1000.;
        s.animate=true;
        s.controls_opacity=1.;
        s.activity_scales=[0.65,1.0,0.78];
        s.activity_opacity=1.;
        s
    }

    a.layout.card.w=420.;
    a.layout.card.x=(a.layout.host.w-a.layout.card.w)/2.;
    a.layout.card.h=crate::layout::music_height(0.0,12.5);
    a.frame=Frame::expanded();

    for (file, frost, opacity, label) in [
        ("01-acrylic-card-frost-0.png", 0., 70., "0% 磨砂 · 清晰封面背景"),
        ("02-acrylic-card-frost-40.png", 40., 65., "40% 磨砂 · 柔化质感"),
        ("03-acrylic-card-frost-80.png", 80., 75., "80% 磨砂 · 浓醇氛围色场"),
    ] {
        a.settings["AcrylicCardFrost"]=json!(frost);
        a.settings["AcrylicCardOpacity"]=json!(opacity);
        let mut s=make_scene(a);
        s.title=label;
        render_settled(&mut r,&mut s)?;
        r.snapshot(&dir.join(file))?;
        files.push(file);
    }

    a.settings["CoverBackground"]=json!(true);
    a.settings["AcrylicCardFrost"]=json!(95.);
    a.settings["AcrylicCapsuleFrost"]=json!(25.);
    a.settings["AcrylicCapsuleOpacity"]=json!(70.);
    a.frame=Frame::hidden(a.options());
    let mut s4=make_scene(a);
    render_settled(&mut r,&mut s4)?;
    r.snapshot(&dir.join("04-acrylic-capsule-cover.png"))?;
    files.push("04-acrylic-capsule-cover.png");

    a.renderer=Some(r);
    std::fs::write(dir.join("acrylic-cover.json"),serde_json::to_vec_pretty(&json!({"images":files}))?)?;
    Ok(())
}
