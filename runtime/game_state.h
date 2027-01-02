/* Camera grid IDs 3 and 4 belong to the two resident palms. */
enum { CAMERA_HOTEL = 1, CAMERA_GROUND = 2, CAMERA_FACADE = 5 };

struct State {
    int x,y,heading,speed,stage,hits,buttons,frames,vblanks,worst;
    int gear,peak_gear,heap_bytes,vram_bytes,dented;
    int grounded,travel[4],hit_wheel,curb_rise,curb_crossings,camera_distance,camera_obstacle,solid_kind,solid_hits,map_active,map_zoomed,map_center_x,stream,on_foot,player_x,player_y,player_heading,steps,clip_preview,fx_visible,clock_minute,lamps_visible,actor_mask,city_loads,city_drawn,path_moves,path_distance[2],building_pages,backdrop,traffic_near,max_packets;
    int health,weapon,ammo,clip_ammo,shots,combat_hits,money,wanted;
    int skid_segments,vehicle_model,orbit_yaw,orbit_pitch,radio,radio_chunks,smoke_visible,sparks_visible;
    int front_roll,rear_roll,city_evictions,radio_underruns,signal_lights,vehicle_lights,vehicle_height,vehicle_health,death_until,blood_pools,explosions,damage_particles,reverse_lights,police_beacons,siren_volume,trainer_active;
    int side_velocity,yaw_velocity,forward_fraction,sliding_wheels,locked_wheels,spinning_wheels;
    int body_roll,roll_velocity,body_pitch,wheel_mask,body_lift;
    int jump_phase,jump_lift;
    unsigned near_building_slots,far_building_slots;
    int sand_ruts,sand_dust,grass_tracks;
    int story_step,title_active,title_row,card_result,save_generation;
    int lance_car;
    unsigned safehouses_owned;
    int story_movie,story_movie_frame,story_suit,story_passenger,passenger_x,passenger_y,passenger_z;
    unsigned skyline_slots, duplicate_building_slots;
    int player_packets,city_reuses;
    unsigned bush_views; // Bits 0..5 are submitted sprite views, bit 6 selects a detailed bush.
};
