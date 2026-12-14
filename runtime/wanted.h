/* Wanted stars are driven by crime severity and elapsed video ticks. */
static int crime_points, next_cooling;
static void report_crime(int severity){
    if(police_disabled)return;
    crime_points+=severity;
    if(crime_points>600)crime_points=600;
    run.wanted=(crime_points+99)/100;
    next_cooling=VSync(-1)+60*30;
}

static void update_wanted(void){
    if(run.health<=0){
        crime_points=0;
        run.wanted=0;
    }else if(crime_points && VSync(-1)>=next_cooling){
        crime_points=crime_points>100?crime_points-100:0;
        run.wanted=(crime_points+99)/100;
        next_cooling=VSync(-1)+60*20;
    }
}
