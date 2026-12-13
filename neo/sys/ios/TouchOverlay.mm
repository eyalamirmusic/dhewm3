/*
===========================================================================

dhewm 3 on eacp - the on-screen touch controls on iOS.

The web build's sys/web/touch.js, as a native view: the same layout, the same
controls and the same entry points into the engine (sys/eacp/Touch.h), so the
two behave alike and Input.cpp has one touch feed rather than two.

  - left part of the screen: a floating stick, wherever the thumb lands
    (analog: reported to the engine as a gamepad's left stick)
  - anywhere else that is not a button: drag to look; the fire button looks
    too while held, so one thumb can aim and shoot
  - buttons: fire (also the click for the GUIs in the world - Doom 3 has no
    use key), jump, crouch, reload, previous/next weapon, flashlight, PDA,
    run (a toggle) and menu (Escape)

The page's full-screen button has nothing to do here (an app is full screen),
so run takes its place beside menu.

Out of game - a menu, the console, a cinematic - only the menu button is shown,
as on the web, and every other touch falls through this view to the game's,
where eacp turns the first finger into the mouse: a tap in a menu clicks where
it lands. The page has to do that through dhewm3_touch_pointer because a
browser gives it no mouse; here eacp's own touch-to-mouse is the path a menu
already takes, so nothing new is involved.

Everything is laid out inside the safe area, as touch.js does with
env(safe-area-inset-*), and in points, which is what touch.js's CSS pixels are
on a phone.

===========================================================================
*/

#include "IOSHost.h"

#include <eacp/GPU/GPU.h>

#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "sys/eacp/Touch.h"

namespace
{
// touch.js's constants.
constexpr CGFloat lookScale = 2.5;       // engine mouse units per point
constexpr CGFloat stickRadius = 64.0;    // points from the centre to full speed
constexpr CGFloat stickDeadZone = 0.12;  // of stickRadius
constexpr CGFloat stickZone = 0.42;      // the part of the width, from the left, that is the stick's

UIColor* rgba(int r, int g, int b, CGFloat a)
{
    return [UIColor colorWithRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:a];
}

CGFloat clampf(CGFloat lo, CGFloat value, CGFloat hi)
{
    return std::max(lo, std::min(value, hi));
}

enum class FingerKind
{
    stick,
    look,
    button
};

struct Finger
{
    FingerKind kind = FingerKind::look;
    CGPoint origin {};   // the stick's centre
    CGPoint last {};     // the look's previous point
    int action = -1;     // the button's
    bool looks = false;  // the fire button aims while held
};
} // namespace

// One round button. Drawn, not interactive: the overlay takes every touch
// itself, so a finger that slides off a button keeps what it pressed, as a
// pointer captured by the page's button does.
@interface D3TouchButton : UIView
@property(nonatomic) int action;      // -1 for the run toggle
@property(nonatomic) BOOL gameOnly;   // hidden out of game
@property(nonatomic) CGFloat sizeFactor;
@property(nonatomic, strong) UILabel* label;
- (void)setLit:(BOOL)lit;
@end

@implementation D3TouchButton

- (instancetype)initWithTitle:(NSString*)title action:(int)action
{
    self = [super initWithFrame:CGRectZero];

    if (self)
    {
        _action = action;
        _gameOnly = YES;
        _sizeFactor = 1.0;
        self.userInteractionEnabled = NO;
        self.layer.borderWidth = 2.0;
        self.clipsToBounds = YES;

        _label = [[UILabel alloc] initWithFrame:CGRectZero];
        _label.text = title.uppercaseString;
        _label.textAlignment = NSTextAlignmentCenter;
        _label.numberOfLines = 2;
        _label.adjustsFontSizeToFitWidth = YES;
        _label.minimumScaleFactor = 0.6;
        _label.textColor = rgba(255, 255, 255, 0.85);
        [self addSubview:_label];

        [self setLit:NO];
    }

    return self;
}

- (void)setLit:(BOOL)lit
{
    self.backgroundColor = lit ? rgba(190, 40, 26, 0.55) : rgba(20, 20, 20, 0.35);
    self.layer.borderColor = (lit ? rgba(255, 140, 120, 0.7) : rgba(255, 255, 255, 0.35)).CGColor;
}

- (void)layoutSubviews
{
    [super layoutSubviews];
    self.layer.cornerRadius = self.bounds.size.width * 0.5;
    self.label.frame = CGRectInset(self.bounds, 3.0, 3.0);
}

@end

@interface D3TouchOverlay : UIView
- (void)updateWithState:(int)state;
- (void)releaseAll;
@end

@implementation D3TouchOverlay
{
    NSMutableArray<D3TouchButton*>* buttons;
    D3TouchButton* menuButton;
    D3TouchButton* runButton;
    UIView* stick;
    UIView* knob;

    std::map<const void*, Finger> fingers;
    BOOL runOn;
    BOOL shown;
    BOOL inGame;
    BOOL haveState;
}

- (instancetype)initWithFrame:(CGRect)frame
{
    self = [super initWithFrame:frame];

    if (!self)
        return nil;

    self.multipleTouchEnabled = YES;
    self.backgroundColor = UIColor.clearColor;
    self.opaque = NO;
    self.hidden = YES;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;

    stick = [[UIView alloc] initWithFrame:CGRectMake(0, 0, stickRadius * 2, stickRadius * 2)];
    stick.userInteractionEnabled = NO;
    stick.layer.cornerRadius = stickRadius;
    stick.layer.borderWidth = 2.0;
    stick.layer.borderColor = rgba(255, 255, 255, 0.25).CGColor;
    stick.backgroundColor = rgba(20, 20, 20, 0.2);
    stick.alpha = 0.6;
    [self addSubview:stick];

    const CGFloat knobSize = stickRadius * 2 * 0.46;
    knob = [[UIView alloc] initWithFrame:CGRectMake(0, 0, knobSize, knobSize)];
    knob.userInteractionEnabled = NO;
    knob.layer.cornerRadius = knobSize * 0.5;
    knob.backgroundColor = rgba(255, 255, 255, 0.35);
    knob.center = CGPointMake(stickRadius, stickRadius);
    [stick addSubview:knob];

    buttons = [NSMutableArray array];

    auto add = [&](NSString* title, int action, CGFloat size) -> D3TouchButton*
    {
        auto* button = [[D3TouchButton alloc] initWithTitle:title action:action];
        button.sizeFactor = size;
        [buttons addObject:button];
        [self addSubview:button];
        return button;
    };

    add(@"Fire", DHEWM3_TOUCH_FIRE, 1.45);
    add(@"Jump", DHEWM3_TOUCH_JUMP, 1.0);
    add(@"Crouch", DHEWM3_TOUCH_CROUCH, 0.8);
    add(@"Reload", DHEWM3_TOUCH_RELOAD, 0.8);
    add(@"Light", DHEWM3_TOUCH_FLASHLIGHT, 0.8);
    add(@"Wpn ▶", DHEWM3_TOUCH_NEXT_WEAPON, 0.8);
    add(@"◀ Wpn", DHEWM3_TOUCH_PREV_WEAPON, 0.8);
    add(@"PDA", DHEWM3_TOUCH_PDA, 0.8);
    runButton = add(@"Run", -1, 0.8);
    menuButton = add(@"Menu", DHEWM3_TOUCH_MENU, 0.8);
    menuButton.gameOnly = NO;

    return self;
}

// touch.js's CSS, in points: --u is clamp(46px, 11vmin, 70px), and every
// position is an offset from an edge of the safe area.
- (void)layoutSubviews
{
    [super layoutSubviews];

    const auto size = self.bounds.size;
    const auto insets = self.safeAreaInsets;
    const CGFloat vmin = std::min(size.width, size.height) / 100.0;
    const CGFloat u = clampf(46.0, 11.0 * vmin, 70.0);
    const CGFloat m = 3.0 * vmin;

    const CGFloat l = insets.left, r = insets.right, t = insets.top, b = insets.bottom;

    // right/bottom offsets as in the CSS, converted to a frame
    auto place = [&](D3TouchButton* button, bool fromRight, CGFloat x, bool fromBottom, CGFloat y)
    {
        const CGFloat side = u * button.sizeFactor;
        const CGFloat ox = fromRight ? size.width - x - side : x;
        const CGFloat oy = fromBottom ? size.height - y - side : y;
        button.frame = CGRectMake(ox, oy, side, side);

        const CGFloat font = button.action == DHEWM3_TOUCH_FIRE ? clampf(11.0, 2.8 * vmin, 16.0)
                                                                 : clampf(9.0, 2.3 * vmin, 13.0);
        button.label.font = [UIFont systemFontOfSize:font weight:UIFontWeightSemibold];
    };

    for (D3TouchButton* button in buttons)
    {
        switch (button.action)
        {
            case DHEWM3_TOUCH_FIRE: place(button, true, r + m, true, b + 4.0 * vmin); break;
            case DHEWM3_TOUCH_JUMP: place(button, true, r + m + u * 1.65, true, b + m); break;
            case DHEWM3_TOUCH_CROUCH: place(button, true, r + m + u * 2.8, true, b + m); break;
            case DHEWM3_TOUCH_RELOAD: place(button, true, r + m + u * 0.2, true, b + 6.0 * vmin + u * 1.5); break;
            case DHEWM3_TOUCH_FLASHLIGHT: place(button, true, r + m + u * 1.4, true, b + 6.0 * vmin + u * 1.3); break;
            case DHEWM3_TOUCH_NEXT_WEAPON: place(button, true, r + m, false, t + m); break;
            case DHEWM3_TOUCH_PREV_WEAPON: place(button, true, r + m + u * 1.0, false, t + m); break;
            case DHEWM3_TOUCH_PDA: place(button, true, r + m + u * 2.0, false, t + m); break;
            case DHEWM3_TOUCH_MENU: place(button, false, l + m, false, t + m); break;
            default: place(button, false, l + m + u * 1.0, false, t + m); break; // run
        }
    }

    if (![self hasStickFinger])
        [self restStick];
}

- (BOOL)hasStickFinger
{
    for (const auto& entry: fingers)
    {
        if (entry.second.kind == FingerKind::stick)
            return YES;
    }

    return NO;
}

// Where a left thumb rests, clear of the safe-area insets.
- (void)restStick
{
    const auto size = self.bounds.size;
    const auto insets = self.safeAreaInsets;
    const CGFloat vmin = std::min(size.width, size.height) / 100.0;

    stick.alpha = 0.6;
    knob.transform = CGAffineTransformIdentity;
    stick.center = CGPointMake(insets.left + 6.0 * vmin + stickRadius,
                               size.height - insets.bottom - 6.0 * vmin - stickRadius);
}

- (D3TouchButton*)buttonAt:(CGPoint)point
{
    for (D3TouchButton* button in buttons)
    {
        if (!button.hidden && CGRectContainsPoint(button.frame, point))
            return button;
    }

    return nil;
}

// In game every touch is the controls'. Out of game only the menu button is
// theirs, and anything else goes on to the game's view, as the mouse.
- (UIView*)hitTest:(CGPoint)point withEvent:(UIEvent*)event
{
    if (self.hidden || !self.userInteractionEnabled)
        return nil;

    if (!inGame)
        return [self buttonAt:point] != nil ? self : nil;

    return [self pointInside:point withEvent:event] ? self : nil;
}

// A finger, by whatever identifies it: a UITouch, or the self-test's own keys
// (DHEWM3_IOS_TOUCH_SELFTEST, below), which drive these same three methods.
- (void)fingerDown:(const void*)key at:(CGPoint)point
{
    D3TouchButton* button = [self buttonAt:point];

    if (button == runButton)
    {
        runOn = !runOn;
        [runButton setLit:runOn];
        dhewm3_touch_action(DHEWM3_TOUCH_RUN, runOn ? 1 : 0);
        return;
    }

    if (button != nil)
    {
        auto finger = Finger {};
        finger.kind = FingerKind::button;
        finger.action = button.action;
        finger.looks = button.action == DHEWM3_TOUCH_FIRE;
        finger.last = point;
        fingers[key] = finger;
        [button setLit:YES];
        dhewm3_touch_action(button.action, 1);
        return;
    }

    if (!inGame)
        return;

    if (![self hasStickFinger] && point.x < self.bounds.size.width * stickZone)
    {
        auto finger = Finger {};
        finger.kind = FingerKind::stick;
        finger.origin = point;
        fingers[key] = finger;
        stick.center = point;
        stick.alpha = 1.0;
        knob.transform = CGAffineTransformIdentity;
        return;
    }

    auto finger = Finger {};
    finger.kind = FingerKind::look;
    finger.last = point;
    fingers[key] = finger;
}

- (void)fingerMoved:(const void*)key to:(CGPoint)point
{
    auto found = fingers.find(key);

    if (found == fingers.end())
        return;

    auto& finger = found->second;

    if (finger.kind == FingerKind::stick)
    {
        [self moveStick:finger to:point];
    }
    else if (finger.kind == FingerKind::look || finger.looks)
    {
        const CGFloat dx = point.x - finger.last.x;
        const CGFloat dy = point.y - finger.last.y;
        finger.last = point;

        if (dx != 0.0 || dy != 0.0)
            dhewm3_touch_look((float) (dx * lookScale), (float) (dy * lookScale));
    }
}

- (void)fingerUp:(const void*)key
{
    auto found = fingers.find(key);

    if (found == fingers.end())
        return;

    const auto finger = found->second;
    fingers.erase(found);
    [self releaseFinger:finger];
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    for (UITouch* touch in touches)
        [self fingerDown:(__bridge const void*) touch at:[touch locationInView:self]];
}

- (void)moveStick:(const Finger&)finger to:(CGPoint)point
{
    CGFloat dx = point.x - finger.origin.x;
    CGFloat dy = point.y - finger.origin.y;
    const CGFloat length = std::hypot(dx, dy);

    if (length > stickRadius)
    {
        dx *= stickRadius / length;
        dy *= stickRadius / length;
    }

    knob.transform = CGAffineTransformMakeTranslation(dx, dy);

    const CGFloat amount = std::min<CGFloat>(1.0, length / stickRadius);

    if (amount <= stickDeadZone)
    {
        dhewm3_touch_stick(0.0f, 0.0f);
        return;
    }

    const CGFloat scaled = (amount - stickDeadZone) / (1.0 - stickDeadZone);
    const CGFloat safeLength = std::max<CGFloat>(length, 1e-6);
    dhewm3_touch_stick((float) (dx / safeLength * scaled), (float) (dy / safeLength * scaled));
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    for (UITouch* touch in touches)
        [self fingerMoved:(__bridge const void*) touch to:[touch locationInView:self]];
}

- (void)releaseFinger:(const Finger&)finger
{
    if (finger.kind == FingerKind::stick)
    {
        dhewm3_touch_stick(0.0f, 0.0f);
        [self restStick];
    }
    else if (finger.kind == FingerKind::button)
    {
        for (D3TouchButton* button in buttons)
        {
            if (button.action == finger.action)
                [button setLit:NO];
        }

        dhewm3_touch_action(finger.action, 0);
    }
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    for (UITouch* touch in touches)
        [self fingerUp:(__bridge const void*) touch];
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    [self touchesEnded:touches withEvent:event];
}

- (void)releaseAll
{
    auto held = fingers;
    fingers.clear();

    for (const auto& entry: held)
        [self releaseFinger:entry.second];

    if (runOn)
    {
        runOn = NO;
        [runButton setLit:NO];
        dhewm3_touch_action(DHEWM3_TOUCH_RUN, 0);
    }

    [self restStick];
}

// touch.js's update(): bits from dhewm3_touch_state - 1 takes input, 2 in
// game, 4 a menu, 8 the console, 16 wanted. Shown while the engine takes input
// and in_touchControls wants them (by default always here: an iPhone's or an
// iPad's primary pointer is a finger); the gameplay controls only in game,
// which is relative-mouse mode with no menu and no console down.
- (void)updateWithState:(int)state
{
    const BOOL show = (state & DHEWM3_TOUCH_STATE_INPUT) != 0
                      && (state & DHEWM3_TOUCH_STATE_WANTED) != 0;

    if (!haveState || show != shown)
    {
        shown = show;
        self.hidden = !show;

        if (!show)
            [self releaseAll];
        else
            [self restStick];
    }

    const BOOL game = (state & DHEWM3_TOUCH_STATE_GAME) != 0
                      && (state & (DHEWM3_TOUCH_STATE_MENU | DHEWM3_TOUCH_STATE_CONSOLE)) == 0;

    if (!haveState || game != inGame)
    {
        inGame = game;
        [self releaseAll];

        stick.hidden = !game;

        for (D3TouchButton* button in buttons)
            button.hidden = button.gameOnly && !game;

        if (game)
            [self startSelfTestIfAsked];
    }

    haveState = YES;
}

/*
    DHEWM3_IOS_TOUCH_SELFTEST=1 in the environment (simctl launch passes
    SIMCTL_CHILD_DHEWM3_IOS_TOUCH_SELFTEST=1 on) plays a fixed sequence of
    fingers through fingerDown/fingerMoved/fingerUp the first time the player
    is in game: the stick pushed forward, fire held and dragged to aim, a drag
    on the look area, a jump and a weapon switch. The Simulator has no way to
    inject touches from the command line, so this is how the controls' path
    into the engine is exercised without a finger; UIKit's own delivery of a
    touch to this view is the one part it does not cover. Each step prints a
    line, and with +set in_debugInput 1 the engine prints every key the touch
    feed presses and releases.
*/
- (void)startSelfTestIfAsked
{
    static bool ran = false;
    const char* flag = getenv("DHEWM3_IOS_TOUCH_SELFTEST");

    if (ran || flag == nullptr || flag[0] != '1')
        return;

    ran = true;

    static char stickKey, fireKey, lookKey, tapKey;
    const void* stickFinger = &stickKey;
    const void* fireFinger = &fireKey;
    const void* lookFinger = &lookKey;
    const void* tapFinger = &tapKey;

    __weak D3TouchOverlay* weakSelf = self;

    auto after = [weakSelf](double seconds, const char* what, void (^step)(D3TouchOverlay*)) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t) (seconds * NSEC_PER_SEC)),
                       dispatch_get_main_queue(),
                       ^{
                           D3TouchOverlay* overlay = weakSelf;

                           if (overlay == nil)
                               return;

                           if (what[0] != '\0')
                           {
                               printf("touch selftest: %s\n", what);
                               fflush(stdout);
                           }
                           step(overlay);
                       });
    };

    auto centre = [](UIView* view) { return view.center; };

    const CGPoint stickAt = centre(stick);
    D3TouchButton* fire = nil;
    D3TouchButton* jump = nil;
    D3TouchButton* next = nil;

    for (D3TouchButton* button in buttons)
    {
        if (button.action == DHEWM3_TOUCH_FIRE)
            fire = button;
        else if (button.action == DHEWM3_TOUCH_JUMP)
            jump = button;
        else if (button.action == DHEWM3_TOUCH_NEXT_WEAPON)
            next = button;
    }

    const CGPoint fireAt = centre(fire);
    const CGPoint jumpAt = centre(jump);
    const CGPoint nextAt = centre(next);
    const CGPoint lookAt = CGPointMake(self.bounds.size.width * 0.65, self.bounds.size.height * 0.45);

    after(3.0, "stick down", ^(D3TouchOverlay* o) { [o fingerDown:stickFinger at:stickAt]; });
    after(3.2, "stick pushed forward (full)", ^(D3TouchOverlay* o) {
        [o fingerMoved:stickFinger to:CGPointMake(stickAt.x, stickAt.y - stickRadius)];
    });
    after(3.4, "fire held", ^(D3TouchOverlay* o) { [o fingerDown:fireFinger at:fireAt]; });
    after(3.6, "fire dragged 40pt left to aim", ^(D3TouchOverlay* o) {
        [o fingerMoved:fireFinger to:CGPointMake(fireAt.x - 40.0, fireAt.y)];
    });
    after(6.0, "fire released", ^(D3TouchOverlay* o) { [o fingerUp:fireFinger]; });
    after(6.2, "stick released", ^(D3TouchOverlay* o) { [o fingerUp:stickFinger]; });
    after(6.4, "look drag down", ^(D3TouchOverlay* o) { [o fingerDown:lookFinger at:lookAt]; });
    for (int i = 1; i <= 10; ++i)
    {
        after(6.4 + i * 0.03, i == 10 ? "look dragged 120pt right" : "", ^(D3TouchOverlay* o) {
            [o fingerMoved:lookFinger to:CGPointMake(lookAt.x + 12.0 * i, lookAt.y)];
        });
    }
    after(6.9, "look drag up", ^(D3TouchOverlay* o) { [o fingerUp:lookFinger]; });
    after(7.2, "jump tapped", ^(D3TouchOverlay* o) { [o fingerDown:tapFinger at:jumpAt]; });
    after(7.35, "jump released", ^(D3TouchOverlay* o) { [o fingerUp:tapFinger]; });
    after(7.6, "next weapon tapped", ^(D3TouchOverlay* o) { [o fingerDown:tapFinger at:nextAt]; });
    after(7.75, "next weapon released", ^(D3TouchOverlay* o) { [o fingerUp:tapFinger]; });
    after(8.0, "done", ^(D3TouchOverlay*) {});
}

@end

namespace dhewm3::IOS
{
namespace
{
D3TouchOverlay* overlay = nil;
}

void attachTouchOverlay(eacp::GPU::GPUView& view)
{
    auto* host = (__bridge UIView*) view.getHandle();

    if (host == nil || overlay != nil)
        return;

    overlay = [[D3TouchOverlay alloc] initWithFrame:host.bounds];
    [host addSubview:overlay];

    // This platform has on-screen controls; in_touchControls says when.
    dhewm3_touch_host_attached();
}

void frame()
{
    if (overlay == nil)
        return;

    // The overlay was added before eacp had finished building the view's
    // own subtree; keep it on top of anything added since.
    if (overlay.superview.subviews.lastObject != overlay)
        [overlay.superview bringSubviewToFront:overlay];

    [overlay updateWithState:dhewm3_touch_state()];
}

void releaseTouchControls()
{
    [overlay releaseAll];
}
} // namespace dhewm3::IOS
