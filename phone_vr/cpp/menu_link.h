// Between the menu over the game (app/cpp/xr_shim.cpp, built as libmetulas_menu.so) and the phone's VR system (phone_xr.cpp, libmetulas_xr.so).
#pragma once
struct MenuLink {
    // the menu's side
    int (*ask)(int toggle);                                 // 1: open or close it. 0: only ask. Answers 0 when it can't show in this game now, 1 closed, 2 open (as it is after this), 3 the menu is a window of Metulas over the game
    bool (*hit)(const float from[3], const float dir[3]);   // does this ray meet one of its windows (LOCAL space)
    // the phone's side
    void (*shown)(bool open);
    int (*hands)();                                         // 0: none to see, 1: a finger points, 2: controllers to see (phone viewer, gamepad)
};
#define METULAS_MENU_LINK "metulasMenuLink"                 // void metulasMenuLink(MenuLink *), exported by libmetulas_xr.so
