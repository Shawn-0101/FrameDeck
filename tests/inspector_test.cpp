#include "inspector.h"
#include "media.h"
#include <QtWidgets>
#include <cmath>
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
#define NEAR(a, b) CHECK(std::abs((a) - (b)) < 1e-6)
#define FIND(var, Type, name) auto* var = in.findChild<Type*>(name); if (!var) { std::printf("FAIL line %d: no widget %s\n", __LINE__, name); return 1; }

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    useDataTemp();

    Timeline tl;
    tl.clips.push_back(Clip::media(ClipKind::Video, "a.mp4", 10, 0, 0));    // 0
    tl.clips.push_back(Clip::media(ClipKind::Video, "b.mp4", 10, 10, 0));   // 1, touches 0
    tl.clips.push_back(Clip::media(ClipKind::Image, "i.png", 5, 0, 1));     // 2
    tl.clips.push_back(Clip::media(ClipKind::Audio, "s.wav", 10, 0, 3));    // 3
    Clip t; t.kind = ClipKind::Text; t.still = true; t.out = 3; t.track = 2;
    tl.clips.push_back(t);                                                  // 4

    Inspector in(&tl);
    int commits = 0, changes = 0;
    Timeline last;
    in.commit = [&](Timeline b) { ++commits; last = std::move(b); };
    QObject::connect(&in, &Inspector::changed, [&] { ++changes; });

    // video clip: spin box edit
    in.showClip(0);
    CHECK(commits == 0);
    FIND(xSpin, QDoubleSpinBox, "xSpin");
    xSpin->setValue(10);
    NEAR(tl.clips[0].tf.x, 0.1);
    CHECK(changes == 1 && commits == 1);
    NEAR(last.clips[0].tf.x, 0);

    // slider drag: live changes, one commit on release
    FIND(op, QSlider, "opacitySlider");
    emit op->sliderPressed();
    op->setValue(50);
    op->setValue(60);
    CHECK(changes == 3 && commits == 1);
    NEAR(tl.clips[0].tf.opacity, 0.6);
    emit op->sliderReleased();
    CHECK(commits == 2);
    NEAR(last.clips[0].tf.opacity, 1);

    // colour preset, crop, mute
    FIND(look, QComboBox, "colorPreset");
    look->setCurrentIndex(1);
    NEAR(tl.clips[0].color.saturation, 0);
    CHECK(commits == 3);
    in.showClip(0);
    FIND(cropL, QDoubleSpinBox, "cropLSpin");
    cropL->setValue(20);
    NEAR(tl.clips[0].tf.cropL, 0.2);
    FIND(mute, QCheckBox, "muted");
    mute->setChecked(true);
    CHECK(tl.clips[0].muted && commits == 5);

    // speed: overlap refused, valid change accepted
    tl.magnetMain = false;                               // a packed Main track makes room instead
    FIND(sp, QDoubleSpinBox, "speedSpin");
    sp->setValue(0.5);                                   // 20 s long, next clip starts at 10 s
    NEAR(tl.clips[0].speed, 1);
    NEAR(sp->value(), 1);
    CHECK(commits == 5);
    CHECK(!in.findChild<QLabel*>("speedMsg")->text().isEmpty());
    sp->setValue(2);
    NEAR(tl.clips[0].length(), 5);
    CHECK(commits == 6);

    // reset restores defaults
    in.findChild<QPushButton*>("resetTransform")->click();
    NEAR(tl.clips[0].tf.x, 0);
    NEAR(tl.clips[0].tf.opacity, 1);
    CHECK(commits == 7);
    NEAR(last.clips[0].tf.x, 0.1);
    CHECK(tl.clips[0].tf.cropL > 0.19);                  // crop has its own reset

    // background, blend, mask: one undo step per gesture, reset restores defaults
    {
        in.showClip(0);
        const int c0 = commits;
        FIND(fm, QComboBox, "fillMode");
        fm->setCurrentIndex(1);
        CHECK(tl.clips[0].fill == Fill::Blur && commits == c0 + 1 && last.clips[0].fill == Fill::None);
        FIND(fb, QSlider, "fillBlurSlider");
        emit fb->sliderPressed(); fb->setValue(20); fb->setValue(80); emit fb->sliderReleased();
        NEAR(tl.clips[0].fillBlur, 0.8);
        CHECK(commits == c0 + 2 && std::abs(last.clips[0].fillBlur - 0.5) < 1e-6);
        FIND(bm, QComboBox, "blend");
        bm->setCurrentIndex(int(Blend::Screen));
        CHECK(tl.clips[0].blend == Blend::Screen && commits == c0 + 3);
        FIND(ms, QComboBox, "maskShape");
        ms->setCurrentIndex(int(MaskShape::Star));
        CHECK(tl.clips[0].mask.shape == MaskShape::Star && commits == c0 + 4);
        FIND(mw, QDoubleSpinBox, "maskWSpin");
        mw->setValue(40);
        NEAR(tl.clips[0].mask.w, 0.4);
        FIND(mf, QDoubleSpinBox, "maskFeatherSpin");
        mf->setValue(10);
        NEAR(tl.clips[0].mask.feather, 0.1);
        FIND(ma, QDoubleSpinBox, "maskAngleSpin");
        ma->setValue(30);
        NEAR(tl.clips[0].mask.angle, 30);
        FIND(mx, QDoubleSpinBox, "maskCxSpin");
        mx->setValue(25);
        NEAR(tl.clips[0].mask.cx, 0.25);
        FIND(inv, QCheckBox, "maskInvert");
        inv->setChecked(true);
        CHECK(tl.clips[0].mask.invert && commits == c0 + 9);
        in.findChild<QPushButton*>("resetMask")->click();
        CHECK(tl.clips[0].mask.shape == MaskShape::None && !tl.clips[0].mask.invert && commits == c0 + 10);
        in.findChild<QPushButton*>("resetBackground")->click();
        CHECK(tl.clips[0].fill == Fill::None && tl.clips[0].blend == Blend::Screen);   // blend belongs to Transform
        in.showClip(4);                                    // text: blend only, no fill or mask
        CHECK(in.findChild<QComboBox*>("blend") && !in.findChild<QComboBox*>("maskShape") && !in.findChild<QComboBox*>("fillMode"));
        in.showClip(0);
        tl.clips[0].blend = Blend::Normal;
        commits = c0;                                      // the checks below count from here
    }

    // transition only with a neighbour (undo the speed-up so the clips touch again)
    tl.clips[0].speed = 1;
    in.showClip(0);
    CHECK(!in.findChild<QComboBox*>("transitionType"));
    in.showClip(1);
    FIND(tt, QComboBox, "transitionType");
    tt->setCurrentIndex(1);
    CHECK(tl.clips[1].transition == Transition::Crossfade && commits == 8);

    // image: no speed, no audio
    in.showClip(2);
    CHECK(!in.findChild<QDoubleSpinBox*>("speedSpin") && !in.findChild<QDoubleSpinBox*>("volumeSpin"));
    FIND(sc, QDoubleSpinBox, "scaleSpin");
    sc->setValue(150);
    NEAR(tl.clips[2].tf.scale, 1.5);
    CHECK(commits == 9);

    // audio clip
    in.showClip(3);
    CHECK(!in.findChild<QDoubleSpinBox*>("xSpin"));
    FIND(vol, QDoubleSpinBox, "volumeSpin");
    vol->setValue(50);
    NEAR(tl.clips[3].volume, 0.5);
    FIND(fi, QDoubleSpinBox, "fadeInSpin");
    fi->setValue(1.5);
    NEAR(tl.clips[3].fadeIn, 1.5);
    CHECK(in.findChild<QDoubleSpinBox*>("speedSpin") && commits == 11);

    // text clip: typing is one undo step, committed on focus out
    in.showClip(4);
    FIND(te, QPlainTextEdit, "text");
    te->setPlainText("hello");
    CHECK(tl.clips[4].text == "hello" && commits == 11);
    QFocusEvent fo(QEvent::FocusOut);
    QApplication::sendEvent(te, &fo);
    CHECK(commits == 12 && last.clips[4].text.isEmpty());
    FIND(bold, QCheckBox, "bold");
    bold->setChecked(false);
    CHECK(!tl.clips[4].style.bold && commits == 13);
    FIND(ts, QDoubleSpinBox, "textSizeSpin");
    ts->setValue(10);
    NEAR(tl.clips[4].style.size, 0.1);
    CHECK(in.findChild<QDoubleSpinBox*>("xSpin"));        // text has Transform

    // selecting never commits
    const int before = commits;
    in.showClip(0); in.showClip(1); in.showClip(-1);
    CHECK(commits == before);

    // project
    FIND(cv, QComboBox, "canvasPreset");
    cv->setCurrentIndex(1);
    CHECK(tl.width == 1080 && tl.height == 1920 && commits == before + 1);
    CHECK(last.width == 1920);
    FIND(fps, QComboBox, "fps");
    fps->setCurrentIndex(4);
    NEAR(tl.fps, 60);
    in.findChild<QPushButton*>("resetCanvas")->click();
    CHECK(tl.width == 1920 && tl.height == 1080 && tl.fps == 30);

    // effects
    in.showClip(0);
    FIND(blurSpin, QDoubleSpinBox, "blurSpin");
    const int c0 = commits;
    blurSpin->setValue(40);
    NEAR(tl.clips[0].fx.blur, 0.4);
    CHECK(commits == c0 + 1);
    NEAR(last.clips[0].fx.blur, 0);
    FIND(shp, QSlider, "sharpenSlider");
    emit shp->sliderPressed();
    shp->setValue(30);
    shp->setValue(50);
    CHECK(commits == c0 + 1);
    emit shp->sliderReleased();
    NEAR(tl.clips[0].fx.sharpen, 0.5);
    CHECK(commits == c0 + 2);
    FIND(vg, QDoubleSpinBox, "vignetteSpin");
    vg->setValue(25);
    NEAR(tl.clips[0].fx.vignette, 0.25);
    FIND(ck, QCheckBox, "chromaKey");
    ck->setChecked(true);
    CHECK(tl.clips[0].fx.chromaKey && commits == c0 + 4);
    in.findChild<QPushButton*>("pickBlue")->click();
    CHECK(tl.clips[0].fx.keyColor == QColor(0, 0, 255) && commits == c0 + 5);
    in.findChild<QPushButton*>("pickGreen")->click();
    CHECK(tl.clips[0].fx.keyColor == QColor(0, 255, 0));
    FIND(ks, QDoubleSpinBox, "keySimilaritySpin");
    ks->setValue(50);
    NEAR(tl.clips[0].fx.keySimilarity, 0.5);
    FIND(kb, QDoubleSpinBox, "keyBlendSpin");
    kb->setValue(20);
    NEAR(tl.clips[0].fx.keyBlend, 0.2);
    CHECK(in.findChild<QPushButton*>("keyColor") && in.findChild<QPushButton*>("lutChoose"));
    tl.clips[0].fx.lut = "x.cube";
    in.showClip(0);
    FIND(ls, QDoubleSpinBox, "lutStrengthSpin");
    ls->setValue(50);
    NEAR(tl.clips[0].fx.lutStrength, 0.5);
    const int c1 = commits;
    in.findChild<QPushButton*>("lutClear")->click();
    CHECK(tl.clips[0].fx.lut.isEmpty() && commits == c1 + 1);
    in.findChild<QPushButton*>("resetEffects")->click();
    CHECK(tl.clips[0].fx.isIdentity() && tl.clips[0].fx.lutStrength == 1 && commits == c1 + 2);
    CHECK(tl.clips[0].color.saturation == 0);            // colour untouched by the effects reset
    in.showClip(3);
    CHECK(!in.findChild<QDoubleSpinBox*>("blurSpin"));   // audio: no effects
    in.showClip(0);

    // keyframes: a video clip 20..30 (the playhead is in timeline seconds)
    tl.clips.push_back(Clip::media(ClipKind::Video, "k.mp4", 10, 20, 0));
    const int K = int(tl.clips.size()) - 1;
    Clip& kc = tl.clips[K];
    double sought = -1;
    QObject::connect(&in, &Inspector::seekRequested, [&](double t) { sought = t; });
    in.showClip(K);
    in.setPlayhead(5);                                   // outside the clip: no keyframe here
    FIND(dia, QPushButton, "keyDiamondTransform");
    FIND(diaA, QPushButton, "keyDiamondAudio");
    FIND(prevT, QPushButton, "prevKeyTransform");
    FIND(nextT, QPushButton, "nextKeyTransform");
    CHECK(!dia->isEnabled() && !diaA->isEnabled());
    in.setPlayhead(22);
    CHECK(dia->isEnabled() && !dia->property("filled").toBool() && !prevT->isEnabled() && !nextT->isEnabled());
    const int k0 = commits;
    dia->click();                                        // add
    CHECK(kc.keys.size() == 1 && std::abs(kc.keys[0].t - 2) < 1e-9 && commits == k0 + 1);
    CHECK(dia->property("filled").toBool() && diaA->property("filled").toBool());
    CHECK(last.clips[K].keys.empty());                // the undo state is the one without keys
    FIND(kx, QDoubleSpinBox, "xSpin");
    kx->setValue(10);                                    // with keys: edits the key, not the plain transform
    NEAR(kc.keys[0].tf.x, 0.1);
    NEAR(kc.tf.x, 0);
    CHECK(commits == k0 + 2);
    in.setPlayhead(25);                                  // another time: the next edit creates a key there
    CHECK(!dia->property("filled").toBool() && prevT->isEnabled() && !nextT->isEnabled());
    NEAR(kx->value(), 10);                               // shows the held value
    kx->setValue(30);
    CHECK(kc.keys.size() == 2 && std::abs(kc.keys[1].t - 5) < 1e-9 && commits == k0 + 3);
    NEAR(kc.keys[1].tf.x, 0.3);
    NEAR(kc.keys[0].tf.x, 0.1);
    CHECK(dia->property("filled").toBool());
    in.setPlayhead(23.5);                                // halfway (smooth): the editors show the animated value
    NEAR(kx->value(), 20);
    FIND(kop, QSlider, "opacitySlider");
    emit kop->sliderPressed();                           // a drag creates one key and one undo step
    kop->setValue(50);
    kop->setValue(40);
    CHECK(commits == k0 + 3);
    emit kop->sliderReleased();
    CHECK(commits == k0 + 4 && kc.keys.size() == 3 && std::abs(kc.keys[1].t - 3.5) < 1e-9);
    NEAR(kc.keys[1].tf.opacity, 0.4);
    NEAR(kc.keys[1].tf.x, 0.2);                          // the new key started from the shown value
    FIND(kvol, QDoubleSpinBox, "volumeSpin");
    kvol->setValue(50);                                  // Audio section edits the same key
    NEAR(kc.keys[1].volume, 0.5);
    NEAR(kc.volume, 1);
    CHECK(commits == k0 + 5);
    dia->click();                                        // remove
    CHECK(kc.keys.size() == 2 && !dia->property("filled").toBool() && commits == k0 + 6);
    in.setPlayhead(25);
    prevT->click();
    NEAR(sought, 22);
    in.setPlayhead(22);
    nextT->click();
    NEAR(sought, 25);
    diaA->click();                                       // the Audio diamond works the same way
    CHECK(kc.keys.size() == 1 && commits == k0 + 7);
    in.setPlayhead(25);
    dia->click();                                        // last key: its value becomes the plain transform
    CHECK(kc.keys.empty() && commits == k0 + 8);
    NEAR(kc.tf.x, 0.3);
    kx->setValue(40);                                    // no keys: edits tf as before
    NEAR(kc.tf.x, 0.4);
    CHECK(kc.keys.empty() && commits == k0 + 9);
    const int k1 = commits;
    in.setPlayhead(1); in.setPlayhead(26);               // moving the playhead never commits
    CHECK(commits == k1);
    in.showClip(3);                                      // audio clip: only the Audio section has a diamond
    CHECK(!in.findChild<QPushButton*>("keyDiamondTransform") && in.findChild<QPushButton*>("keyDiamondAudio"));
    in.showClip(0);

    // animation: In / Out combo + duration, one undo step per change; Typewriter only for text; none for audio
    FIND(animIn, QComboBox, "animIn");
    FIND(animInDur, QDoubleSpinBox, "animInDurSpin");
    FIND(animOut, QComboBox, "animOut");
    FIND(animOutDur, QDoubleSpinBox, "animOutDurSpin");
    CHECK(animIn->count() == 10 && !animInDur->isEnabled() && !animOutDur->isEnabled());
    const int an = commits;
    animIn->setCurrentIndex(int(Anim::Fade));
    CHECK(tl.clips[0].anim.in == Anim::Fade && commits == an + 1 && last.clips[0].anim.in == Anim::None && animInDur->isEnabled());
    animInDur->setValue(1.5);
    NEAR(tl.clips[0].anim.inDur, 1.5);
    CHECK(commits == an + 2);
    animOut->setCurrentIndex(int(Anim::Zoom));
    animOutDur->setValue(0.8);
    CHECK(tl.clips[0].anim.out == Anim::Zoom && commits == an + 4);
    NEAR(tl.clips[0].anim.outDur, 0.8);
    in.findChild<QPushButton*>("resetAnimation")->click();
    CHECK(tl.clips[0].anim.in == Anim::None && tl.clips[0].anim.out == Anim::None && commits == an + 5);
    NEAR(tl.clips[0].anim.inDur, 0.5);
    in.showClip(4);                                      // text clip
    FIND(textIn, QComboBox, "animIn");
    CHECK(textIn->count() == 11 && textIn->itemText(10) == "Typewriter");
    textIn->setCurrentIndex(int(Anim::Typewriter));
    CHECK(tl.clips[4].anim.in == Anim::Typewriter);
    in.showClip(2);                                      // image
    CHECK(in.findChild<QComboBox*>("animIn")->count() == 10);
    in.showClip(3);                                      // audio
    CHECK(!in.findChild<QComboBox*>("animIn"));
    in.showClip(-1);
    CHECK(!in.findChild<QComboBox*>("animIn"));

    // reduce noise (Audio) and Reverse (Speed): one undo step per gesture, none for images / text
    {
        in.showClip(0);
        const int n0 = commits;
        FIND(dn, QSlider, "denoiseSlider");
        emit dn->sliderPressed(); dn->setValue(30); dn->setValue(70); emit dn->sliderReleased();
        NEAR(tl.clips[0].denoise, 0.7);
        CHECK(commits == n0 + 1 && last.clips[0].denoise == 0);
        FIND(rv, QCheckBox, "reversed");
        rv->setChecked(true);
        CHECK(tl.clips[0].reversed && commits == n0 + 2 && !last.clips[0].reversed);
        in.findChild<QPushButton*>("resetAudio")->click();
        CHECK(tl.clips[0].denoise == 0 && tl.clips[0].reversed && commits == n0 + 3);   // Reverse belongs to Speed
        in.showClip(3);                                    // audio clip has both
        CHECK(in.findChild<QSlider*>("denoiseSlider") && in.findChild<QCheckBox*>("reversed"));
        in.showClip(2);
        CHECK(!in.findChild<QCheckBox*>("reversed") && !in.findChild<QSlider*>("denoiseSlider"));
        in.showClip(4);
        CHECK(!in.findChild<QCheckBox*>("reversed") && !in.findChild<QSlider*>("denoiseSlider"));
    }

    // curve of a segment: the combo next to the diamond sets it for the key at or before the playhead; locked tracks are read-only
    {
        Clip& kk = tl.clips[K];
        kk.keys = {Keyframe(), Keyframe()};
        kk.keys[1].t = 4;
        in.showClip(K);
        in.setPlayhead(21);
        FIND(curve, QComboBox, "keyCurveTransform");
        FIND(curveA, QComboBox, "keyCurveAudio");
        CHECK(curve->isEnabled() && curve->count() == 4 && curve->currentText() == "Ease in-out");
        const int c0 = commits;
        curve->setCurrentIndex(0);
        emit curve->activated(0);
        CHECK(commits == c0 + 1 && kk.keys[0].ease1 == kKeyEases[0].ease1 && kk.keys[0].ease2 == kKeyEases[0].ease2);
        CHECK(curveA->currentText() == "Linear" && last.clips[K].keys[0].ease2 == 1);
        curve->setCurrentIndex(1);
        emit curve->activated(1);
        CHECK(kk.keys[0].ease1 == 0 && std::abs(kk.keys[0].ease2 - 2.0 / 3) < 1e-12 && curve->currentText() == "Ease in");
        kk.keys[0].ease1 = 0.4;
        in.setPlayhead(22);
        CHECK(curve->count() == 5 && curve->currentText() == "Custom");
        in.setPlayhead(25);                                  // on the last key: no segment starts here
        CHECK(!curve->isEnabled() && !curveA->isEnabled() && curve->currentIndex() == -1);
        in.setPlayhead(21);

        tl.tracks[0].locked = true;
        in.showClip(K);
        const int c1 = commits;
        CHECK(in.findChild<QLabel*>("lockedHint") && in.findChild<QLabel*>("lockedHint")->text() == "Track is locked");
        CHECK(!in.findChild<QDoubleSpinBox*>("xSpin")->isEnabled() && !in.findChild<QPushButton*>("keyDiamondTransform")->isEnabled());
        CHECK(!in.findChild<QComboBox*>("keyCurveTransform")->isEnabled() && !in.findChild<QPushButton*>("resetTransform")->isEnabled());
        CHECK(!in.toggleKeyframe() && commits == c1);
        in.setPlayhead(22);
        CHECK(!in.findChild<QPushButton*>("keyDiamondTransform")->isEnabled() && !in.findChild<QComboBox*>("keyCurveTransform")->isEnabled());
        tl.tracks[0].locked = false;
        in.showClip(K);
        CHECK(!in.findChild<QLabel*>("lockedHint") && in.findChild<QDoubleSpinBox*>("xSpin")->isEnabled());
    }

    if (fails) return 1;
    std::puts("inspector_test OK");
    return 0;
}
