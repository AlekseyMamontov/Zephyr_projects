///////////////////////// Write char to window Screen Panel //////////////////////////////

int write_char_tft (struct TFT_screen_panel *panel,uint8_t symvol){
	
	MCP23017_TFT *chip = &(panel->tft_model-> chip); 
	struct TFT_windows *window = panel->window;


	chip->msg[0].addr = chip->address;							
	chip->msg[0].flags = 0;
	chip->msg[0].buf = panel->buf;							
	chip->rdwr.msgs = chip->msg;
	chip->rdwr.nmsgs = 1;		

        	
	uint8_t  color_msb = window->color_font >> 8;
	uint8_t  color_lsb = window->color_font & 0xFF;
	uint8_t  background_msb = window->color_background >> 8;
	uint8_t  background_lsb = window->color_background & 0xFF;	
	uint16_t  sizeXfont = window->font[0];
	uint16_t  colXbayt = (window->font[0])/8;
	uint16_t  sizeYfont = (window->font[1]);

	int  znak = (symvol*sizeYfont*colXbayt)+2;
	int len_byte = 1;
	panel->buf[0] = GPIOA;

	
		for( uint8_t n=0; n < sizeYfont; n++){
					
			for (uint8_t l=0; l < colXbayt; l++){

				for (uint8_t i=0; i<8 ; i++){
				
					if (((window->font[znak])&(1<<(7-i)))!=0){
									
						panel->buf[len_byte++]= color_msb;
						panel->buf[len_byte++]= data_on; 
						panel->buf[len_byte++]= color_msb;
						panel->buf[len_byte++]= data_of;
						
						panel->buf[len_byte++]= color_lsb;
						panel->buf[len_byte++]= data_on;					
						panel->buf[len_byte++]= color_lsb;
						panel->buf[len_byte++]= data_of;
						//printf ("1");
					} else {
						
						panel->buf[len_byte++]= background_msb;
						panel->buf[len_byte++]= data_on;
						panel->buf[len_byte++]= background_msb;
						panel->buf[len_byte++]= data_of;
						
						panel->buf[len_byte++]= background_lsb; 
						panel->buf[len_byte++]= data_on;						
						panel->buf[len_byte++]= background_lsb;
						panel->buf[len_byte++]= data_of;
						
						//printf ("0");
					};
								
				};
			znak ++;
			};


//printf("\n");
};


								
		chip->msg[0].len = len_byte;								
					
		int chip_write  = ioctl(chip->bus_open, I2C_RDWR, &(chip->rdwr));
		if ( chip_write < 0 ) perror("I2C erorr rdwr");

};
////////////////////////////// print char ////////////////////////////////////////////////

int print_char_tft (struct TFT_screen_panel *panel,uint8_t symvol){

struct TFT_windows *window = panel->window;
uint16_t x0,x1,y0,y1,res;
	
	 x0 = (window->font[0])*(window->cursor_x)+(window->image_x0);	
	 x1 = x0 + ((window->font[0])-1);
	  
		if(x1 > window->image_x1 ){	x0 = window->image_x0;
									x1 = x0 + ((window->font[0])-1);
									window->cursor_x = 0;
									window->cursor_y = window->cursor_y + 1;
								};
	 
	y0 = (window->font[1])*(window->cursor_y)+(window->image_y0);
	y1 = y0 + ((window->font[1])-1);
	
		if(y1 > window->image_y1 ){	y0 = window->image_y0;
									y1 = y0 + ((window->font[1])-1);
									window->cursor_y = 0;
								};
	if(symvol >= 0x20) {

	symvol = symvol - 0x20;	
	tft_dynamicWindow(panel,x0,y0,x1,y1);
	write_char_tft(panel, symvol);
	
	};	

	window->cursor_x = (window->cursor_x) + 1;

};
///////////////////////////// init MCP23017 and TFT /////////////////////////////////////


int init_TFT_panel(struct TFT_screen_panel *panel){
	
int d = 0, i;
uint8_t data8_size = 0;
struct timespec pause;
uint8_t *init_buf = panel->tft_model->init_display;

MCP23017_TFT *chip = &(panel->tft_model->chip); 

	chip->msg[0].addr = chip->address;							
	chip->msg[0].flags = 0;
	chip->msg[0].buf = panel->buf;							
	chip->rdwr.msgs = chip->msg;
	chip->rdwr.nmsgs = 1;

	panel->buf[0] = GPIOA;
	
while(*(init_buf + d) != STOP_INIT ){
		
	switch (*(init_buf + d)){ 
				
		case PAUSE_INIT:
		d++;
		pause.tv_sec = 0;
	    pause.tv_nsec = *(init_buf + d) * 100000000;
		nanosleep(&pause,NULL);
		d++;					 		
		break;
		
		default :
				
		i = 1;				
		
		panel->buf[i++]   = *(init_buf + d);
		panel->buf[i++] = comm_on;
		panel->buf[i++] = *(init_buf + d++);
		panel->buf[i++] = comm_of;
				
		data8_size = *(init_buf + d++);
		
			for(uint8_t s=0 ; s < data8_size; s++ ){
						
				panel->buf[i++] = *(init_buf + d);
				panel->buf[i++] = data_on;
				panel->buf[i++] = *(init_buf + d++);
				panel->buf[i++] = data_of;			
				
			};
		
		chip->msg[0].len = i;
		
/*  test code		
		for( int t=0; t < i; t++){printf ("%0x",panel->buf[t]);}
		printf (" -> %d \n",i);
*/		
				
		int chip_write  = ioctl(chip->bus_open, I2C_RDWR, &(chip->rdwr));
		if ( chip_write < 0 ) perror("I2C erorr  function : init_TFT_panel");
						
		break;		
		
	};
		
  };
 
};


/////////////////////////////////// print script ///////////////////////////////////////

// Takes an array (arr8bit) for text output etc., optionally -
// the function can be extended without limit - the main thing is
// not to get carried away )),  the array ends with [00].

void tft_printf(struct TFT_screen_panel *panel, uint8_t *massiv){
	
	int i=0;
	
	while (massiv[i]){
	
	 if (massiv[i] >= 0x20){
		
		print_char_tft(panel,massiv[i]);
		
		}else { switch (massiv[i]){
			
					case SET_cursorX: //set cursor X
						i++;
						panel->window->cursor_x = massiv[i]; 
						break;
					case SET_cursorY:
						i++;
						panel->window->cursor_y = massiv[i];
						break;
					
					case SET_font:
						i++;
						panel->window->color_font = massiv[i];
						panel->window->color_font = panel->window->color_font << 8;
						i++;
						panel->window->color_font = panel->window->color_font | massiv[i];
						break;
					case SET_background:
						i++;
						panel->window->color_background = massiv[i];
						panel->window->color_background = panel->window->color_background << 8;
						i++;
						panel->window->color_background = panel->window->color_background | massiv[i];
					break;
					
					case SET_font18pt:
						panel->window->font = console18pt;
					break;
						
					case SET_font8pt:
						panel->window->font = console8pt;
					break;
					
					case SET_fontNumber:
					panel->window->font = number20pt;
					//printf("Array %d \n", i);
					break;
					
					case 0x0D :
						panel->window->cursor_x = 0;
						panel->window->cursor_y = panel->window->cursor_y +1 ;
					break;						
				};
			};
		i++;
	};


};

///////////////////////////////////////////////////////////////////////////////////////
//  Build the initial working screen  											    ///
///////////////////////////////////////////////////////////////////////////////////////

void build_info_block_to_display(struct TFT_screen_panel *panel){
		
	for (int i=0;i < panel->N_info_block; i++){
		
			tft_printf(panel, panel->info_block[i]->init_block);		
	};
	

};
/////////////////////////////////////////////////////////////////////////////////////////
// Just refresh the line 															   //
/////////////////////////////////////////////////////////////////////////////////////////

void tft_print_change_block(struct TFT_screen_panel *panel, int n_block,int n_fast_block){
	
	panel->info_block[n_block]->lock_change = n_block+1;
	
	tft_printf(panel,panel->info_block[n_block]->change_block[n_fast_block]);
	tft_printf(panel,panel->info_block[n_block]->change_text[n_fast_block]);
	
	panel->info_block[n_block]->lock_change = 0;
		
};


/////////////////////////////////////////////////////////////////////////////////////////
// 	Refresh all parameters on the screen												   // 
/////////////////////////////////////////////////////////////////////////////////////////

void update_change_full_block_to_display(struct TFT_screen_panel *panel){
	
	
	for (int i=0;i < panel->N_info_block; i++){

	   if(panel->info_block[i]->N_change_block == 0) continue;
			
		for(int s=0; s < panel->info_block[i]->N_change_block; s++){				
			tft_printf(panel, panel->info_block[i]->change_block[s]);	
			tft_printf(panel, panel->info_block[i]->change_text[s]);
		};	
	};
		
};

///////////////////////////////////////////////////////////////////////////////////////////
// Depending on the pin value the text background is highlighted or the other way round.				//	
//////////////////////////////////////////////////////////////////////////////////////////

void tft_fast_change_led (struct TFT_screen_panel *panel, int n_block,int n_fast_block){
	
	uint8_t per = panel->info_block[n_block]->get_pin(panel->info_block[n_block]->pin[n_fast_block]);
	
	if(per == panel->info_block[n_block]->pin_previous_values[n_fast_block]) return;

	
	panel->info_block[n_block]->pin_previous_values[n_fast_block] = per;
	uint16_t per1 = panel->window->color_background;
	
// Compare the bit value with the bit marked as the enabling one and draw the background under the text accordingly 
	
	if(per == 1) { ///////////////fix this!!!!
		    panel->window->color_background = panel->info_block[n_block]->indikator_on_color[n_fast_block];
	}else{  panel->window->color_background = panel->info_block[n_block]->indikator_off_color[n_fast_block];}
	
	tft_printf(panel, panel->info_block[n_block]->change_block[n_fast_block]);
	tft_printf(panel,panel->info_block[n_block]->change_text[n_fast_block]);				
	
	panel->window->color_background = per1;				

	};

/////////////////////////////////////////////////////////////////////////////////////////////////

// Update the number on the screen from sensors, detectors  
// used in the info_block structure -> Change_InfoBlock ()								        

	
void tft_fast_change_number (struct TFT_screen_panel *panel, int n_block,int n_fast_block){
	
uint8_t per,per1;

	panel->info_block[n_block]->lock_change = n_block+1;
 
	tft_printf(panel, panel->info_block[n_block]->change_block[n_fast_block]); // block number and the element in the block.

// Walk through the string; if the digit on the screen equals the digit received from the sensor, the character is not drawn	
		
	for(int r=0; r< panel->info_block[n_block]->N_change_char_text[n_fast_block]; r++){
		
		per  = panel->info_block[n_block]->new_change_txt[n_fast_block][r];
		per1 = panel->info_block[n_block]->change_text[n_fast_block][r];
		panel->info_block[n_block]->change_text[n_fast_block][r] = per;
			
			if(per == per1) per = 0x1f; // the character is not drawn on the screen, but the position is advanced				
			print_char_tft (panel,per);
	};
	
	panel->info_block[n_block]->lock_change = 0;
};	


///////////////////////////////////////////////////////////////////////////////////////
//  Refresh the parameters on the screen that are monitored in real time)))			//
//////////////////////////////////////////////////////////////////////////////////////

int fast_change_block_to_display (struct TFT_screen_panel *panel){
		
	int status_visible = 0;	
		
// Walk through the blocks on the panel

	  for (int i=0;i < panel->N_info_block; i++){			

// Walk through the elements of the selected block, assuming they must be updated continuously
// these elements must be at the start of the list

	   if(panel->info_block[i]->N_fast_change_block == 0) continue; // there are none, go on to another block
	   
		for(int s=0; s < panel->info_block[i]->N_fast_change_block; s++){	// N_fast - tells how many of them are in the block

// Call the handler for the element in the block, each element has its own handler
// or just duplicate it, otherwise a Segmentation fault is guaranteed
// panel->info_block[i] -> Change_InfoBlock[s](panel,i,s); 
// 0 - skip ; 1 - draw; 2...254 - delay before drawing ;255 - draw continuously		
		
			if(*panel->info_block[i]->visible_block[s] > 0) { 
			
					//status_visible += (*panel->info_block[i]->visible_block[s]);
			
				if(*panel->info_block[i]->visible_block[s] < 0xff) {
					
					status_visible ++;
					
					if(!(--(*panel->info_block[i]->visible_block[s]))) panel->info_block[i]->Change_InfoBlock[s](panel,i,s);
								
				}else {panel->info_block[i] -> Change_InfoBlock[s](panel,i,s);}
									
			};				
		}; 	
	 };	
	 
return status_visible;	 
};
	

/////////////////////////////////////////////////////////////////////////////////////////////////	
// This block contains the routines that serve the menu, based on linked lists   		  // 
// Menu_Line - information about one line 													 //
// TFT_menu  - holds all the information about the menu, lists, service routines etc.         //																			
/////////////////////////////////////////////////////////////////////////////////////////////


#define MAX_line_menu 4 // maximum number of menus shown on the screen.

struct TFT_menu;

struct Menu_line{
	
	uint8_t *text;
	
	struct Menu_line *prev;
	struct Menu_line *next;
	struct Menu_line *submenu;
	struct Menu_line *exit;
	
	uint8_t number;
	 void 	 *data;
	void (*activation_menu_line)(struct TFT_menu *);
	 
};

struct TFT_menu{
	
	struct Menu_line *selected_line;
	struct TFT_info_block info_block;
	
	uint8_t max_menu_line ; 
	uint8_t n_selected_menu_line;
	uint8_t *visible_selection_on[MAX_line_menu]; // to be reworked
	uint8_t *visible_selection_off[MAX_line_menu];
	
	
	
	void (*tft_menu_up)(struct TFT_menu *menu);
	void (*tft_menu_down)(struct TFT_menu *menu);
	void (*tft_menu_enter)(struct TFT_menu *menu);
	void (*tft_menu_change)(struct TFT_menu *menu); 
	void (*tft_clean_change_text)(struct TFT_menu *menu);
};



///////////////Rebuild the text of the N menu lines for display////////////////

void tft_menu_changes(struct TFT_menu *menu){
	
 struct Menu_line *n_line;
 n_line = menu->selected_line;

	for (int i =0;i< menu->info_block.N_change_block;i++){				
			menu->info_block.change_text[i] = n_line->text;
			*menu->info_block.visible_block[i] = 1;	
			n_line = n_line->next;
	};
	
};
////////////////  Show all menu blocks ///////////

void tft_menu_visible(struct TFT_menu *menu){
 for (int i =0;i< menu->info_block.N_change_block;i++){
	*menu->info_block.visible_block[i] = 1;	
	};			
};

// Clear the change_text array, to build the highlight or remove it.
// on the next pass of tft_fast_change_number
// it could be cleared until 0 is found - that would be universal
// but there is a chance it would wipe everything if it never finds it))

void tft_clean_change_text (struct TFT_menu *menu){

uint8_t n = menu->n_selected_menu_line;

	for(int i=0;i < menu->info_block.N_change_char_text[n]; i++){
		menu->info_block.change_text[n][i] = 0x1f;
		};	 
};

//........ Remove the highlight from the line.........//

void tft_menu_deselect_line(struct TFT_menu *menu){
	
uint8_t n = menu->n_selected_menu_line;
	menu->info_block.change_block[n] = menu->visible_selection_off[n];
	*menu->info_block.visible_block[n] = 1;
};

//...........Set the line highlight....//

void tft_menu_selection_line(struct TFT_menu *menu,uint8_t n,uint8_t t){
	
	menu->n_selected_menu_line = n;
	menu->info_block.change_block[n] = menu->visible_selection_on[n];
	*menu->info_block.visible_block[n] = t;
};

//////////////// Go down the menu /////////////////////////////

void tft_menu_down(struct TFT_menu *menu){

	if(menu->selected_line->next == NULL) return;	

	uint8_t n = menu->n_selected_menu_line;
   
	// lock for menu
	if(*menu->info_block.visible_block[n]) return;
	
	if((n+1) < menu->info_block.N_change_block){	 
	//remove the text highlight
	tft_menu_deselect_line (menu);
	//go to the new line 
	menu->selected_line = menu->selected_line->next;	
	// and highlight the text
	tft_menu_selection_line (menu,++n,1);	
}else{
	tft_menu_deselect_line (menu);	
	menu->selected_line = menu->selected_line->next;	
	menu->tft_menu_change(menu);			
	tft_menu_selection_line (menu,0,1);
	};	
};

/////////////// Go up the menu//////////////////////////////

void tft_menu_up(struct TFT_menu *menu){

	if(menu->selected_line->prev == NULL) return;	
	uint8_t n = menu->n_selected_menu_line;	

	if(*menu->info_block.visible_block[n]) return;
		
 if(n){	tft_menu_deselect_line (menu);
		menu->selected_line = menu->selected_line->prev;  
		tft_menu_selection_line (menu,--n,2);					
}else{
		uint8_t n_size=menu->info_block.N_change_block;
		tft_menu_deselect_line (menu);

		for (uint8_t i=0; i < n_size; i++){
			 menu->selected_line = menu->selected_line->prev;
			if(menu->selected_line->prev == NULL) break;
		};
					
		menu->tft_menu_change(menu);				
		for (uint8_t i=0; i < n_size-1; i++){menu->selected_line = menu->selected_line->next;};		
		tft_menu_selection_line (menu,n_size-1,1);			
	};	
	
};


/////////////////// Enter a submenu //////////////////////////////// 

void tft_menu_submenu(struct TFT_menu *menu){
	
  if(menu->selected_line->submenu == NULL) return;

	uint8_t n = menu->n_selected_menu_line;
   
	if(*menu->info_block.visible_block[n]) return;
		
    tft_menu_deselect_line (menu);
  	menu->selected_line = menu->selected_line->submenu;	
	menu->tft_menu_change(menu);
	tft_menu_selection_line (menu,0,1);
	
};
	
////////////////// Leave a submenu ///////////////////////////////
	
void tft_menu_exit(struct TFT_menu *menu){
	
	
  if(menu->selected_line->exit == NULL) return;

	uint8_t n = menu->n_selected_menu_line;
	
	if(*menu->info_block.visible_block[n]) return;
	
	tft_menu_deselect_line (menu);		
	menu->selected_line = menu->selected_line->exit;	
	menu->tft_menu_change(menu);	
	tft_menu_selection_line (menu,0,1);
	
};
	
////// for now nothing is activated, null function//////////////// 

void tft_menu_no_activation(struct TFT_menu *menu){};
	
////////////////// Activate the line function//////////////////////

void tft_menu_enter(struct TFT_menu *menu){
	
	menu->selected_line->activation_menu_line(menu);

};


////////////////// Convert an integer (32 bit) to its character representation to char////////////

uint32_t tft_data_to_char_table[11] ={
	0,
	1,
	10,
	100,
	1000,
	10000,
	100000,
	1000000,
	10000000,
	100000000,
	1000000000,
};

void tft_data_to_char(struct TFT_info_block *info_block, // structure for showing info on the tft
								uint8_t n_block, 		 // element number in info_block
								uint32_t length,    	 // length of the number 
								uint32_t data_to_char){	 // number

 uint8_t i,numeral,symbol = 0x20; 
 uint8_t max_char_text = info_block->N_change_char_text[n_block];
 
 if(max_char_text < length && length == 0 ) 
		return perror("not correct data to char \n");
	
 uint8_t correct = max_char_text - length;	
 if(correct) for(i=0; i<correct;i++)
			 info_block->new_change_txt[n_block][i] = symbol;
				
 uint32_t del = tft_data_to_char_table[length];  ///del /=10;	
	
	for(i=0;i<length;i++){	
		
	   if(data_to_char >= del){numeral = data_to_char/del; 
							   data_to_char %=del;
							   symbol = 0x30;
		}else numeral = 0;									    
	
	if ((del /= 10) < 1) symbol = 0x30;
	
	info_block->new_change_txt[n_block][i+correct] = symbol + numeral;						
	};
	
*info_block->visible_block[n_block] = 1;	
};

/******************************************************************************************
 * 	Ring buffer of commands and data 													  *								 * 
 ******************************************************************************************/
 
int tft_set_command(struct TFT_screen_panel *panel, uint8_t command, void *data){

   uint8_t res;
    
	if(pthread_mutex_lock(&panel->lock_command)) perror("error mutex lock buffer_command \n");
	
	 res = panel->position_buffer + (panel->num_commands++);
	 panel->buffer_command[res] = command;
	 panel->buffer_data[res] = data;

	if(pthread_mutex_unlock(&panel->lock_command)) perror("error mutex unlock buffer_command \n");	
	
	//printf("buffer position %d num_command %d  res %d  \n",panel->position_buffer,panel->num_commands,res);
};

/*________________________________________________________________________*/

int tft_get_command(struct TFT_screen_panel *panel){

uint8_t res = 0;

  if(panel->num_commands) { 
	
  	if(!pthread_mutex_trylock(&panel->lock_command)){
		
		panel->data = panel->buffer_data[panel->position_buffer];
		res = panel->buffer_command[panel->position_buffer++];
		panel->command = res;
		panel->num_commands--;	
	
	pthread_mutex_unlock(&panel->lock_command);};	
  };
return res;
};

/***********************************************************************
 * TFT panel - the screen is updated in a separate thread		   *
 ***********************************************************************/

#define TFT_CYCLE 1
#define TFT_MENU_UP 2
#define TFT_MENU_DOWN 3
#define TFT_MENU_ENTER 4
#define TFT_FAST_CLEAR 10
#define TFT_CLEAR 11
#define TFT_BUILD_INFO_BLOCK 12
#define TFT_UPDATE_CHANGE_BLOCK 13
#define TFT_DISABLE 14
#define TFT_ENABLED 15
#define TFT_INIT 16
#define TFT_PAUSE 0

void pthread_tft_panel(void *n_panel){
	
 struct TFT_screen_panel *panel;
 panel  = (struct TFT_screen_panel *) n_panel;
 MCP23017_TFT *chip = &panel->tft_model->chip;
 struct TFT_menu *menu;
 //120 ms reset tft
 struct timespec pause;
 
 uint8_t command;
 void *data;
	
 while(panel->command){


	if(panel->num_commands){
			
	if(pthread_mutex_trylock(&panel->lock_command)){		
		command = TFT_CYCLE;
	}else{				
		panel->data = panel->buffer_data[panel->position_buffer];
		command = panel->buffer_command[(panel->position_buffer)++];
		(panel->num_commands)--;						
		pthread_mutex_unlock(&panel->lock_command);
	};
		 
	}else command = TFT_CYCLE;


	panel->command = command;
	
	switch (command){
		
		
			case TFT_CYCLE: //runs in a loop rebuilding the screen
            
            
			if(!(fast_change_block_to_display(panel))) 
				//sched_yield();
				// Sleep for a while if no changes are planned for the next pass
				// so as not to load the CPU with constant running around the ring ))

				nanosleep (&panel->time.it_value,NULL);  
	
			break;
			
			case TFT_MENU_UP: 			
			menu = (struct TFT_menu *) panel->data;
			menu->tft_menu_up(menu);									 
			break;
			
			case TFT_MENU_DOWN: 				
			menu = (struct TFT_menu *) panel->data;
			menu->tft_menu_down(menu);						
			break;
					  
			case TFT_MENU_ENTER: //runs in a loop rebuilding the screen			
			menu = (struct TFT_menu *) panel->data;
			menu->tft_menu_enter(menu);			
			
			break;		  
					  
						 					  
			case TFT_FAST_CLEAR: //		
			write_tft_clear_fast(panel,0x00);
			break;
			
			case TFT_CLEAR: //
			tft_clear_window(panel);
			break;
			
			case TFT_BUILD_INFO_BLOCK:
			build_info_block_to_display (panel);
			break;

			case TFT_UPDATE_CHANGE_BLOCK:
			update_change_full_block_to_display(panel);
			break;		
						
			case TFT_DISABLE:
			write_tft_command(panel,0x28);
			
			break;	
			
			case TFT_ENABLED:
			write_tft_command(panel,0x29);
			break;	
			
			case TFT_INIT:
			
			
			tft_write_byte_to_mcp(chip,0x05,0);
			tft_write_byte_to_mcp(chip,0x0A,0);
			
			// mcp chip - set the default values
			// on initialization set the values in these registers. 
			chip->registr[IODIRA] = 0xFF;
			chip->registr[IODIRB] = 0xFF;
			chip->registr[OLATA]  = 0;
			chip->registr[OLATB]  = 0b00011111;
			
			for (int i=0 ; i <0x16 ; i++)
			tft_write_byte_to_mcp(chip,i,chip->registr[i]);
			
			tft_write_byte_to_mcp(chip,IODIRA,0);
			tft_write_byte_to_mcp(chip,IODIRB,0);

			tft_write_byte_to_mcp(chip, OLATB, 0b00010111); // reset
			tft_write_byte_to_mcp(chip, OLATB, 0b00011111);
						
			pause.tv_sec = 0;
			pause.tv_nsec = 150000000;
						
			nanosleep(&pause,NULL); //150ms, without it there will be artifacts.
			
			// Enable so that bytes are written in a circle (for the screen)
			tft_write_byte_to_mcp(chip,IOCON, 0b00100000);  
			init_TFT_panel(panel);
			
			break;				
						
			default: sched_yield();
	};	
};	
			
pthread_exit(NULL);	
};

/*----------------------------------------------------------------------*
 * Screen initialization and start. 										*
 * ---------------------------------------------------------------------*/

void pthread_start_tft_panel(struct TFT_screen_panel *panel){
 
 if (tft_open_mcp_i2c (&panel->tft_model->chip) < 0){
	 perror("I2C erorr open() tft_open_mcp_i2c ");
	 exit(-1);
	 };
 
 int potok = pthread_create(&panel->tft_thread,NULL,(void*)pthread_tft_panel,(void *) panel);
 if (potok){printf("ERROR; return code from pthread_create() is %d\n", potok);exit(-1);};

};





