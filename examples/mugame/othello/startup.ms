module othello.startup;

import std.tensor as tensor;
import std.tensor.resident as resident;
import std.io as io;
import othello.network as network;
import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.key as key;
import mugame.time as time;
from mugame.color import rgb;
from mugame.surface import Surface;
from mugame.sdl import Font;

# Present each startup stage before entering model loading or cold inference.
export def show(screen:Surface,face:Font,title_face:Font,message:String,detail:String,controls:String,stage:Int):Unit {
    val center=screen.get_width()/2;
    draw.fill(screen,rgb(16,26,23));
    draw.circle(screen,rgb(31,83,65),center,260,76,0);
    draw.circle(screen,rgb(20,25,25),center-24,248,29,0);
    draw.circle(screen,rgb(59,67,65),center-24,248,29,2);
    draw.circle(screen,rgb(237,235,222),center+24,277,29,0);
    font.draw_centered(screen,title_face,"OTHELLO",rgb(240,236,220),center,382);
    font.draw_centered(screen,face,message,rgb(225,185,92),center,440);
    font.draw_centered(screen,face,detail,rgb(172,186,179),center,482);
    if(stage>0) {
        for(i in 0:3) {
            var tint=rgb(44,62,52);
            if(i<stage) { tint=rgb(225,185,92); }
            draw.fill_rect(screen,tint,center-150+i*104,538,92,5);
        }
    }
    font.draw_centered(screen,face,controls,rgb(172,186,179),center,600);
    display.flip();
    event.pump();
}

export record Selection { var device:tensor.Device, var running:Bool, var error:String }

# Probe the same resident backend used by the model, including muDNN/muBLAS.
# The checkpoint worker is already running. The menu keeps polling it while
# processing input; Enter requests a start but never waits on the worker.
export def choose(screen:Surface,face:Font,title_face:Font,configured:tensor.Device,job:Int,automatic:Bool):Selection {
    show(screen,face,title_face,"Loading weights in background...","Checking available inference devices","C: CPU   |   G: GPU   |   Enter: start   |   Esc: quit",1);
    val probe=resident.persistent(tensor.auto_device());
    val available=probe.device;
    resident.close(probe);
    val result=Selection(configured,true,"");
    if(result.device.kind==0) { result.device=available; }
    var choosing=true;
    var notice="";
    var requested_start=automatic;
    val clock=time.clock(60);
    while(choosing and result.running) {
        val state=tensor.load_poll(job);
        if(state==2 and result.error=="") {
            result.error=tensor.load_error(job);
            io.write_error("Othello model load failed: "+result.error+"\n");
        }
        var usable=result.device.kind==1;
        if(result.device.kind==2 and available.kind==2) {
            usable=result.device.index<tensor.gpu_device_count();
        }
        var label="GPU unavailable - press C to use CPU";
        if(usable) { label="Selected: "+network.device_label(result.device); }
        var controls="C: CPU   |   G: GPU   |   Enter: start   |   Esc: quit";
        if(available.kind!=2) { controls="C: CPU   |   GPU unavailable   |   Enter: start   |   Esc: quit"; }
        if(automatic) { controls="Esc: quit"; }
        var detail="Loading weights in background";
        if(requested_start) { detail="Starting when weights are ready"; }
        for(i in 0:(time.get_ticks()/350)%3+1) { detail=detail+"."; }
        if(state==1) { detail="Weights ready - Enter to start"; }
        if(notice!="") { detail=detail+" | "+notice; }
        if(state==2) { label="Model loading failed";detail="Check the checkpoint path; Esc to quit"; }
        show(screen,face,title_face,label,detail,controls,0);
        val events=event.get();
        for(i in 0:events.length()) {
            val value=events[i];
            if(event.is_quit(value) or event.is_key(value,key.K_ESCAPE)) { result.running=false; }
            if(not value.repeat) {
                if(event.is_key(value,key.K_C)) { result.device=tensor.cpu();notice=""; }
                if(event.is_key(value,key.K_G)) {
                    if(available.kind==2) { result.device=available;notice=""; }
                    else { notice="GPU unavailable"; }
                }
                # Recompute after C/G so a selection and Enter in one event batch work.
                if(event.is_key(value,key.K_RETURN)) {
                    if(result.device.kind==1 or (available.kind==2 and result.device.index<tensor.gpu_device_count())) {
                        requested_start=true;
                    }
                }
            }
        }
        if(requested_start and state==1) { choosing=false; }
        if(automatic and state==2) { result.running=false; }
        if(choosing and result.running) { clock.tick(); }
    }
    return result;
}
