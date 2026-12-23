module std.time;

# Monotonic elapsed-time clock, independent of local time and clock changes.
export extern def monotonic_ns() : Int;
export extern def sleep_ms(milliseconds : Int) : Unit;

export record LocalTime {
    hour : Int,
    minute : Int,
    second : Int,
    millisecond : Int
}

extern def hour_raw() : Int;
extern def minute_raw() : Int;
extern def second_raw() : Int;
extern def millisecond_raw() : Int;

export def now() : LocalTime {
    return LocalTime(
        hour = hour_raw(),
        minute = minute_raw(),
        second = second_raw(),
        millisecond = millisecond_raw()
    );
}
