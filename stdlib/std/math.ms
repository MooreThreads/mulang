module std.math;

export def abs(x : Int) : Int {
    if (x < 0) {
        return 0 - x;
    }
    return x;
}

export extern def sin(x : Double) : Double;
export extern def cos(x : Double) : Double;
export extern def tan(x : Double) : Double;
export extern def asin(x : Double) : Double;
export extern def acos(x : Double) : Double;
export extern def atan(x : Double) : Double;
export extern def atan2(y : Double, x : Double) : Double;
export extern def sinh(x : Double) : Double;
export extern def cosh(x : Double) : Double;
export extern def tanh(x : Double) : Double;
export extern def asinh(x : Double) : Double;
export extern def acosh(x : Double) : Double;
export extern def atanh(x : Double) : Double;
export extern def exp(x : Double) : Double;
export extern def exp2(x : Double) : Double;
export extern def expm1(x : Double) : Double;
export extern def log(x : Double) : Double;
export extern def log10(x : Double) : Double;
export extern def log2(x : Double) : Double;
export extern def log1p(x : Double) : Double;
export extern def sqrt(x : Double) : Double;
export extern def cbrt(x : Double) : Double;
export extern def ceil(x : Double) : Double;
export extern def floor(x : Double) : Double;
export extern def trunc(x : Double) : Double;
export extern def round(x : Double) : Double;
export extern def fabs(x : Double) : Double;
export extern def fmod(x : Double, y : Double) : Double;
export extern def remainder(x : Double, y : Double) : Double;
export extern def pow(x : Double, y : Double) : Double;
export extern def hypot(x : Double, y : Double) : Double;
export extern def copysign(x : Double, y : Double) : Double;
export extern def fdim(x : Double, y : Double) : Double;
export extern def fmax(x : Double, y : Double) : Double;
export extern def fmin(x : Double, y : Double) : Double;
export extern def erf(x : Double) : Double;
export extern def erfc(x : Double) : Double;
export extern def gamma(x : Double) : Double;
export extern def lgamma(x : Double) : Double;
export extern def isfinite(x : Double) : Bool;
export extern def isinf(x : Double) : Bool;
export extern def isnan(x : Double) : Bool;
export extern def radians(x : Double) : Double;
export extern def degrees(x : Double) : Double;
