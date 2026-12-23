// libraries
#include<stdio.h>
#include<stdlib.h>
#include<string.h>
#include<stdint.h>
#include<stdbool.h>

//1. constants and states
#define total_points 27
#define t_ms_complete 60000U
#define save_file "saved_session.bin"

typedef enum{
    idle=0,
    waiting_sensor,
    acquiring,
    awaiting_ack
} State;

//2. Required 27 points
typedef struct{
    char *path;
    uint32_t freq;
} RequiredPairs;

    //static-> to give permanent memory || const-> no accidental change in these values
static const RequiredPairs req_points[]={
    {"RA", 5000}, {"RA", 20000}, {"RA", 50000}, {"RA", 100000}, {"RA", 200000},
    {"LA", 5000}, {"LA", 20000}, {"LA", 50000}, {"LA", 100000}, {"LA", 200000},
    {"RL", 5000}, {"RL", 20000}, {"RL", 50000}, {"RL", 100000}, {"RL", 200000},
    {"LL", 5000}, {"LL", 20000}, {"LL", 50000}, {"LL", 100000}, {"LL", 200000},
    {"TR", 5000}, {"TR", 20000}, {"TR", 50000}, {"TR", 100000}, {"TR", 200000},
    {"RHF", 50000}, {"LHF", 50000}
};

//3. Data structures and fixed Memory constructs
    //Individual Readings
typedef struct{
    char path[8];
    uint32_t freq;
    float r_ohm;
    float x_ohm;
    char quality[8];
    char origin[16];
    uint32_t t_ms;
} Reading;

    //Entire Session data
typedef struct{
    Reading readings[total_points];
    bool pending_result;
    char session_id[24];
    char device_id[24];
    char firmware[24];
    char calibration_id[24];
    int synthetic;
    int weight_g;
    int height_mm;
    uint32_t start_time_ms;
    uint32_t end_time_ms;
} SessionData;

    // Main Controller
typedef struct{
    State state;
    bool received[total_points]; // an array of 27 slots to track which points have been received
    SessionData session;
} Controller;

static Controller ctrl;

//4. Extra functions (which will be used in between)
    //(a.) state to text for logs || char type as it returns a string
static const char *state_to_text(State state){
    switch(state){
        case idle: 
            return "idle";
        case waiting_sensor: 
            return "waiting_sensor";
        case acquiring: 
            return "acquiring";
        case awaiting_ack: 
            return "awaiting_ack";
        default: 
            return "unknown_state";
    }
}
    //(b.) to change state || only function allowed to do so
static void change_state(State next_state, const char *event, uint32_t t_ms){
    if(ctrl.state != next_state){
        printf("LOG Time: %u | State: %s to %s | Due to event: %s\n", t_ms, state_to_text(ctrl.state), state_to_text(next_state), event);
        ctrl.state = next_state; //like in FSM (verilog), change the current state to next state
    }
}
    //(c.) fuunction to fid the slot number of the input pair (path, freq)
static int slot_num(const char *path, uint32_t freq){
    for(int i=0; i<total_points; i++){
        if(req_points[i].freq==freq && strcmp(req_points[i].path, path)==0){
            return i;
        }
    }
    return -1; //in case the pair doesn't match any required pair
}
    //(d.) fuunction to count how many points have been received so far
static int points_received_count(){
    int count=0;
    for(int i=0; i<total_points; i++){
        if(ctrl.received[i] ==1){
            count++;
        }
    }
    return count;
}
    //(e.) fnxn to clear session RAM to clear an aborted or completed session
static void clear_session(){
    memset(&ctrl.session, 0, sizeof(ctrl.session)); // to clear session records
    memset(&ctrl.received, 0, sizeof(ctrl.received)); // to clear the array recording which points have arrived
}


//5. Storage and sesnding to App
    //(a.) function to save session data || from RAM (ctrl.session) to a .bin file
static void save_to_storage(uint32_t t_ms){
    FILE *fp = fopen(save_file, "wb");
    if(fp != NULL){
        fwrite(&ctrl.session, sizeof(ctrl.session), 1, fp);
        fclose(fp);
        printf("LOG: Time: %u Saved session: %s in local storage\n", t_ms, ctrl.session.session_id);
    }
}
    //(b.) function to load session data from storage to active session
static bool load_from_storage(){
    FILE *fp = fopen(save_file, "rb");
    if(fp==NULL){
        return false;
    }
    size_t is_read = fread(&ctrl.session, sizeof(ctrl.session), 1, fp);
    fclose(fp);
    return (is_read==1 && ctrl.session.pending_result==true);    
}
    //(c.) function to clear session data after ACK from app
static void clear_storage(){
    remove(save_file);
}
    //(d.) fnxn to send result to APP
static void send_result_to_app(uint32_t t_ms){
    SessionData *s=&ctrl.session;
    printf("LOG: Time: %u TX Sending session %s to app\n", t_ms, s->session_id);

    printf("RESULT {\"session_id\":\"%s\",\"device_id\":\"%s\",\"firmware\":\"%s\","
           "\"calibration_id\":\"%s\",\"synthetic\":%d,\"weight_g\":%d,\"height_mm\":%d,"
           "\"points\":[",
           s->session_id, s->device_id, s->firmware,
           s->calibration_id, s->synthetic, s->weight_g, s->height_mm);

    for (int i = 0; i < total_points; i++) {
        Reading *r = &s->readings[i];
        printf("%s{\"path\":\"%s\",\"frequency_hz\":%u,\"r_ohm\":%.3f,\"x_ohm\":%.3f,"
               "\"quality\":\"%s\",\"origin\":\"%s\"}",
               (i > 0) ? "," : "",
               r->path, r->freq, r->r_ohm, r->x_ohm, r->quality, r->origin);
    }
    printf("]}\n");
}

//6. State Machine and Event handling
    //(a.) function to check timeout during 'acquiring' state
static void check_timeout(uint32_t t_ms){
    if(ctrl.state != acquiring){
        return;
    }
    if((t_ms - ctrl.session.start_time_ms) >= t_ms_complete){
        printf("LOG: Time: %u TIMEOUT Session %s timed out after 60s\n",t_ms, ctrl.session.session_id);
        //which points are missing even after the timeout
        for(int i=0; i<total_points; i++){
            if(ctrl.received[i]==0){
                printf("LOG: Time: %u TIMEOUT Missing point: (%s, %uHz)\n", t_ms, req_points[i].path, req_points[i].freq);
            }
        }
        clear_session();
        change_state(idle, "timeout: incomplete scan discarded", t_ms);
    }
}
    //(b.) BOOT: Runs everytime the controller powers on (boot) || to initialize the controller and check for any pending session
static void event_boot(uint32_t boot_time_ms){
    memset (&ctrl, 0, sizeof(ctrl)); // clear entire controler
    ctrl.state = idle; // as we boot, set state to the first state i.e. idle
    printf("LOG: boot time: %u BOOT Controller RAM size = %zu bytes (static allocation of M/M)\n",boot_time_ms, sizeof(ctrl)); // Log for it

    if(load_from_storage()){ // if a pending session was found in storage, restore it to RAM
        printf("LOG: boot time: %u BOOT Restored Un-ACKed session %s after reboot\n", boot_time_ms,ctrl.session.session_id);
        change_state(awaiting_ack, "restored un-ACKed session", boot_time_ms);
    }
}
    //(c.) START: function that runs whenever a new START event arrives || a new person has got on the device
static void event_start(uint32_t t_ms, const char *s_id, const char *d_id, const char *fw, const char *cal_id, int synthetic){
    check_timeout(t_ms);    // checks if a prev scan was timedout, if yes, cleans it up

    if(ctrl.state == awaiting_ack){     //protect any un-ACKed data
        printf("LOG: Time:%u REJECT START %s ignored (waiting for ACK of %s)\n",
               t_ms, s_id, ctrl.session.session_id);
        return;
    }
    clear_session();
    // due to event=start, the details of session and other details need to be stored in RAM
    snprintf(ctrl.session.session_id, sizeof(ctrl.session.session_id), "%s", s_id);
    snprintf(ctrl.session.calibration_id, sizeof(ctrl.session.calibration_id), "%s", cal_id);
    snprintf(ctrl.session.device_id, sizeof(ctrl.session.device_id), "%s", d_id);
    snprintf(ctrl.session.firmware, sizeof(ctrl.session.firmware), "%s", fw);
    ctrl.session.synthetic=synthetic;

    change_state(waiting_sensor, s_id, t_ms); //chnage state from IDLE to WAITING_SENSOR
}
    //(d.) SENSOR:When sensor data has been received
static void event_sensors(const char *s_id, uint32_t t_ms, int height_mm, int weight_g, int contacts, int stable){
    check_timeout(t_ms);
    //if state is wWAITING_SENSOR
    if(ctrl.state == waiting_sensor)
    {
        //strcmp returns 1 if both strings are different (kinda XOR gate)
        if(strcmp(ctrl.session.session_id, s_id) !=0){
            return; //ignore if the session_id doesn't match the current session
        }
        //If session id of incoming data is same as present session
        if(stable==1 && height_mm>0 && weight_g>0 && contacts==8){ // if preliminary check passed, store data in session data (Ram)
            ctrl.session.height_mm=height_mm;
            ctrl.session.weight_g=weight_g;
            ctrl.session.start_time_ms=t_ms;
            //time for this fucntion's log :)
            printf("LOG: Session Start Time: %u SENSORS Ready (weight=%dg height=%dmm contacts=8)\n", t_ms, weight_g, height_mm);
            change_state(acquiring, "sesnor checks passed", t_ms); //change state from WAITING_SENSOR to ACQUIRING
        }
        else{ // if preliminary check failed, log the failure :(
            printf("LOG: Time: %u SENSORS Waiting (stable=%d height=%d contacts=%d)\n", t_ms, stable, height_mm, contacts);
        }
    }
    else if(ctrl.state == acquiring){
        if(contacts <8) // if any contact is lost during acquiring, log it and change state to WAITING_SENSOR
        {
            printf("LOG: Time: %u CONTACT LOSS Session=%s lost contact (contacts=%d)\n", t_ms, ctrl.session.session_id, contacts);
            change_state(idle, "mid-scan contact loss", t_ms);
            clear_session();
        }
    }
}
    // (e.) POINT: When a new point has been received from the sensor (27)
static void event_point(uint32_t t_ms, const char *s_id, float r_ohm, float x_ohm, const char *quality, const char *origin,
                      const char *path, uint32_t freq){
    
    check_timeout(t_ms); //lets check it out: the timeout

    if(ctrl.state != acquiring){
        printf("LOG: Time: %u REJECT %s (%s,%uHz) not acquiring points yet\n",t_ms, s_id, path, freq);
        return;
    } // 1. if not acquiring, ignore the point
    if(strcmp(ctrl.session.session_id, s_id) !=0){
        printf("LOG: Time: %u REJECT %s (%s,%uHz) wrong session_id (active=%s)\n", t_ms, s_id, path, freq, ctrl.session.session_id);
        return;
    } //2.  if session id doesn't match, ignore the point
    if(strcmp(quality, "ok")!=0){
        printf("LOG: Time: %u REJECT %s (%s,%uHz) bad quality\n", t_ms, s_id, path, freq);
        return;
    } // 3. if quality is not ok, ignore the point

    int slot = slot_num(path, freq); // 4. find the slot number of the point
    if(slot == -1){
        printf("LOG: Time: %u REJECT %s (%s,%uHz) point not in req list\n", t_ms, s_id, path, freq);
        return;
    } // 5. if the point is not in the required list, ignore it
    if(ctrl.received[slot]==1){
        printf("LOG: Time: %u REJECT %s (%s,%uHz) duplicate point\n", t_ms, s_id, path, freq);
           return;
        } // 6. if the point has already been received, ignore it

    Reading *r = &ctrl.session.readings[slot]; // store the point in the session data
    // store the point's data in the reading data structure
    snprintf(r->path, sizeof(r->path), "%s", path);
    snprintf(r->quality, sizeof(r->quality), "%s", quality);
    snprintf(r->origin, sizeof(r->origin), "%s", origin);
    r->freq = freq;
    r->r_ohm   = r_ohm;
    r->x_ohm   = x_ohm;
    r->t_ms    = t_ms;
    ctrl.received[slot]=1; // Point has been mared received in the received array

    int count= points_received_count(); // count the number of points received yet
    printf("LOG %u ACCEPT %s (%s,%uHz) R=%.3f X=%.3f [%d/27]\n", t_ms, s_id, path, freq, r_ohm, x_ohm, count); // Another Log :|

    if(count==total_points){
        ctrl.session.pending_result= true;
        ctrl.session.end_time_ms=t_ms;
        /* now save to the storage the data of the session*/ save_to_storage(t_ms);
        //Again lets change the state | now we're just waiting for acknowledgement from teh APP
        change_state(awaiting_ack, "all points(27) received ;)", t_ms);
        send_result_to_app(t_ms);
    }
}
    //(f.) STEP OFF: When the person steps off the device, we need to clear the session data and change state to IDLE
    // s_id gives the session id of the Step off event or cancel/handover; while ctrl,session.session_id gives the session id of the current session in RAM which is being cancelled 
static void event_step_off(uint32_t t_ms, const char *s_id){
    check_timeout(t_ms);
    if(ctrl.state==awaiting_ack || ctrl.state==idle){
        printf("LOG: Time: %u STEP_OFF %s ignored; already in state %s\n", t_ms, s_id, state_to_text(ctrl.state));
    }
    else{ // waiting sensor or acquiring; so need to clean session data and change state to idle
        printf("LOG: Time: %u STEP_OFF Session %s aborted mid-scan\n", t_ms, ctrl.session.session_id);
        clear_session();
        change_state(idle, "the user stepped off while the scan was ongoing", t_ms);
    }
}
    //(g.) CANCEL: same as previous one, but this time the cancel event is sent by the APP
static void event_cancel(uint32_t t_ms, const char *s_id){
    check_timeout(t_ms);
    if(ctrl.state==awaiting_ack || ctrl.state==idle){
        printf("LOG: Time: %u CANCEL %s ignored; already in state %s\n", t_ms, s_id, state_to_text(ctrl.state));
    }
    else{ // waiting sensor or acquiring; so need to clean session data and change state to idle
        printf("LOG: Time: %u CANCEL Session %s aborted mid-scan\n", t_ms, s_id);
        clear_session();
        change_state(idle, "the user stepped off while the scan was ongoing", t_ms);
    }
}
    //(h.) LINK_UP: If waiting for an ACK like after Power-cut, re-sends the saved session with the same session_id
static void event_link_up(uint32_t t_ms){
    // no need to check timeout here, as this event is only sent when the controller is booted
    if(ctrl.state==awaiting_ack && ctrl.session.pending_result==true){
        printf("LOG: Time: %u RETRY Link restored -> resending session %s\n", t_ms, ctrl.session.session_id);
        send_result_to_app(t_ms);
    }
}
    //(i.) ACK: If ACK matches our pending session_id, deletes saved_session.bin, and returns to Idle state
static void event_ack(uint32_t t_ms, const char *s_id){
    if(ctrl.state==awaiting_ack && strcmp(ctrl.session.session_id, s_id)==0){
        printf("LOG: Time: %u ACK Session %s confirmed by app\n", t_ms, s_id);
        clear_storage();
        clear_session();
        change_state(idle, "ACK received from app", t_ms);
    }
}

// Finally got to the Main function :_)
/*WORKING: boot the controller, read one text command at a time from replay.py,
 call the right event_*() function, and say DONE so the caller knows it can send the next event.*/
int main(){
    /* 1. Wipes RAM-> sets state = idle-> prints the static RAM size-> checks if saved_session.bin has an un-ACKed scan left*/
    event_boot(0); // boot(6.b) at the very start, at t_ms=0ms
    printf("READY\n"); //Tells replay.py that booting is finished and the controller is ready to receive commands.
    fflush(stdout); //Forces the "READY\n" text out through the pipe to Python immediately

    char line[256]; //buffer to hold one incoming command line (point)
    /* 2.Reads one full line (up to 255 chars + \0) from stdin (the pipe connected to replay.py)
    When replay.py finishes all events and calls proc.stdin.close(), fgets() returns NULL and the loop exits*/
    while(fgets(line, sizeof(line), stdin) !=NULL){
        char cmd[16] = ""; // 2 empty variables
        uint32_t t_ms = 0;

        if (sscanf(line, "%15s %u", cmd, &t_ms) < 2) { //cmd gets the first string(upto 15chars), t_ms gets the first uint32_t
            continue; // sscanf returns the number of items it assigned, so if it is <2, then there must be some issue in the input
        }
        // switch - case doesn't work n string, so we'll have to go ahead with if-else conditions
        if (strcmp(cmd, "START") == 0) {
            char sid[24], dev[24], fw[24], cal[24];
            int syn = 1;
            if (sscanf(line, "%*s %*u %23s %23s %23s %23s %d", sid, dev, fw, cal, &syn) == 5) { //skip event and timestamp, 3rd-> sid, ...
                event_start(t_ms, sid, dev, fw, cal, syn);
            }
        }
        else if (strcmp(cmd, "SENSORS") == 0) {
            char sid[24];
            int w = 0, h = 0, st = 0, c = 0;
            if (sscanf(line, "%*s %*u %23s %d %d %d %d", sid, &w, &h, &st, &c) == 5) {
                event_sensors(sid, t_ms, h, w, c, st);
            }
        }
        else if (strcmp(cmd, "POINT") == 0) {
            char sid[24], path[8], qual[16], orig[16];
            uint32_t freq = 0;
            double r = 0.0, x = 0.0;
            if (sscanf(line, "%*s %*u %23s %7s %u %lf %lf %15s %15s",
                       sid, path, &freq, &r, &x, qual, orig) == 7) {
                event_point(t_ms, sid, r, x, qual, orig, path, freq);
            }
        }
        else if (strcmp(cmd, "STEP_OFF") == 0) {
            char sid[24] = "NONE";
            sscanf(line, "%*s %*u %23s", sid);
            event_step_off(t_ms, sid);
        }
        else if (strcmp(cmd, "CANCEL") == 0) {
            char sid[24] = "NONE";
            sscanf(line, "%*s %*u %23s", sid);
            event_cancel(t_ms, sid);
        }
        else if (strcmp(cmd, "TICK") == 0) {
            check_timeout(t_ms);
        }
        else if (strcmp(cmd, "LINK_UP") == 0) {
            event_link_up(t_ms);
        }
        else if (strcmp(cmd, "ACK") == 0) {
            char sid[24] = "NONE";
            sscanf(line, "%*s %*u %23s", sid);
            event_ack(t_ms, sid);
        }
        printf("DONE\n");
        fflush(stdout); //Pushes DONE\n (and any LOG/RESULT lines before it) out of C into Python's pipe immediately
    }
    return 0;
}

// END OF PROGRAM :)