module mugame.key;

import mugame.sdl as sdl;

export val K_BACKSPACE : Int = 8;
export val K_TAB : Int = 9;
export val K_RETURN : Int = 13;
export val K_ESCAPE : Int = 27;
export val K_SPACE : Int = 32;
export val K_DELETE : Int = 127;

export val K_0 : Int = 48;
export val K_1 : Int = 49;
export val K_2 : Int = 50;
export val K_3 : Int = 51;
export val K_4 : Int = 52;
export val K_5 : Int = 53;
export val K_6 : Int = 54;
export val K_7 : Int = 55;
export val K_8 : Int = 56;
export val K_9 : Int = 57;

export val K_A : Int = 97;
export val K_B : Int = 98;
export val K_C : Int = 99;
export val K_D : Int = 100;
export val K_E : Int = 101;
export val K_F : Int = 102;
export val K_G : Int = 103;
export val K_H : Int = 104;
export val K_I : Int = 105;
export val K_J : Int = 106;
export val K_K : Int = 107;
export val K_L : Int = 108;
export val K_M : Int = 109;
export val K_N : Int = 110;
export val K_O : Int = 111;
export val K_P : Int = 112;
export val K_Q : Int = 113;
export val K_R : Int = 114;
export val K_S : Int = 115;
export val K_T : Int = 116;
export val K_U : Int = 117;
export val K_V : Int = 118;
export val K_W : Int = 119;
export val K_X : Int = 120;
export val K_Y : Int = 121;
export val K_Z : Int = 122;

export val K_INSERT : Int = 1073741897;
export val K_HOME : Int = 1073741898;
export val K_PAGEUP : Int = 1073741899;
export val K_END : Int = 1073741901;
export val K_PAGEDOWN : Int = 1073741902;
export val K_RIGHT : Int = 1073741903;
export val K_LEFT : Int = 1073741904;
export val K_DOWN : Int = 1073741905;
export val K_UP : Int = 1073741906;

export val K_LCTRL : Int = 1073742048;
export val K_LSHIFT : Int = 1073742049;
export val K_LALT : Int = 1073742050;
export val K_RCTRL : Int = 1073742052;
export val K_RSHIFT : Int = 1073742053;
export val K_RALT : Int = 1073742054;

export val K_F1 : Int = 1073741882;
export val K_F2 : Int = 1073741883;
export val K_F3 : Int = 1073741884;
export val K_F4 : Int = 1073741885;
export val K_F5 : Int = 1073741886;
export val K_F6 : Int = 1073741887;
export val K_F7 : Int = 1073741888;
export val K_F8 : Int = 1073741889;
export val K_F9 : Int = 1073741890;
export val K_F10 : Int = 1073741891;
export val K_F11 : Int = 1073741892;
export val K_F12 : Int = 1073741893;

export val MOD_NONE : Int = 0;
export val MOD_SHIFT : Int = 3;
export val MOD_CTRL : Int = 192;
export val MOD_ALT : Int = 768;
export val MOD_GUI : Int = 3072;

export def pressed(key : Int) : Bool {
    return sdl.key_pressed(key);
}

export def is_pressed(key : Int) : Bool {
    return sdl.key_pressed(key);
}

export def name(key : Int) : String {
    return sdl.key_name(key);
}

export def scancode(key : Int) : Int {
    return sdl.key_scancode(key);
}
