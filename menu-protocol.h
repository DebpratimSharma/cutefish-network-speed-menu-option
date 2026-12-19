#ifndef METER_MENU_PROTOCOL_H
#define METER_MENU_PROTOCOL_H

// Private socket between the Wayland client and its transient toolkit menu.
// Input returns one MenuAction. DRAW instead returns a 2x premultiplied frame.
enum MenuEvent { ENTER, MOVE, LEAVE, PRESS, RELEASE, KEY, DRAW };
enum MenuAction { IDLE, REPAINT, CLOSE, LOGIN, CHECK, QUIT };
struct Input { int type, x, y; };
struct MenuInfo {
    int width, height, radius;
    double material[7], lighting[6], tint[4], saturation, rim;
};
#endif
