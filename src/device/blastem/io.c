/*
 Copyright 2013 Michael Pavone
 This file is part of BlastEm.
 BlastEm is free software distributed under the terms of the GNU General Public License version 3 or greater. See COPYING for full license text.
*/
#include <string.h>
#include <stdlib.h>

#include "host.h"
#include "io.h"

#define CYCLE_NEVER 0xFFFFFFFF
#define MIN_POLL_INTERVAL 6840

const char * device_type_names[] = {
	"None",
	"SMS gamepad",
	"3-button gamepad",
	"6-button gamepad",
	"Mega Mouse",
	"Saturn Keyboard",
	"XBAND Keyboard",
	"Menacer",
	"Justifier",
	"Sega Multi-tap",
	"EA 4-way Play",
	"EA 4-way Play",
	"Sega Parallel Transfer Board",
	"Generic Device",
	"Generic Serial",
	"Heartbeat Personal Trainer"
};

#define GAMEPAD_TH0 0
#define GAMEPAD_TH1 1
#define GAMEPAD_EXTRA 2
#define GAMEPAD_NONE 0xF

#define IO_TH0 0
#define IO_TH1 1
#define IO_STATE 2

enum {
	IO_WRITE_PENDING,
	IO_WRITTEN,
	IO_READ_PENDING,
	IO_READ
};

enum {
	HBPT_NEED_INIT,
	HBPT_IDLE,
	HBPT_CMD_PAYLOAD,
	HBPT_REPLY
};

#define EA_PASSTHRU_MODE 0xFF

typedef struct {
	uint8_t states[2], value;
} gp_button_def;


static gp_button_def button_defs[NUM_GAMEPAD_BUTTONS] = {
	[DPAD_UP] = {.states = {GAMEPAD_TH0, GAMEPAD_TH1}, .value = 0x1},
	[DPAD_DOWN] = {.states = {GAMEPAD_TH0, GAMEPAD_TH1}, .value = 0x2},
	[DPAD_LEFT] = {.states = {GAMEPAD_TH1, GAMEPAD_NONE}, .value = 0x4},
	[DPAD_RIGHT] = {.states = {GAMEPAD_TH1, GAMEPAD_NONE}, .value = 0x8},
	[BUTTON_A] = {.states = {GAMEPAD_TH0, GAMEPAD_NONE}, .value = 0x10},
	[BUTTON_B] = {.states = {GAMEPAD_TH1, GAMEPAD_NONE}, .value = 0x10},
	[BUTTON_C] = {.states = {GAMEPAD_TH1, GAMEPAD_NONE}, .value = 0x20},
	[BUTTON_START] = {.states = {GAMEPAD_TH0, GAMEPAD_NONE}, .value = 0x20},
	[BUTTON_X] = {.states = {GAMEPAD_EXTRA, GAMEPAD_NONE}, .value = 0x4},
	[BUTTON_Y] = {.states = {GAMEPAD_EXTRA, GAMEPAD_NONE}, .value = 0x2},
	[BUTTON_Z] = {.states = {GAMEPAD_EXTRA, GAMEPAD_NONE}, .value = 0x1},
	[BUTTON_MODE] = {.states = {GAMEPAD_EXTRA, GAMEPAD_NONE}, .value = 0x8},
};

io_port *find_gamepad(sega_io *io, uint8_t gamepad_num)
{
	for (int i = 0; i < 3; i++)
	{
		io_port *port = io->ports + i;
		if (port->device_type < IO_MOUSE && port->device.pad.gamepad_num == gamepad_num) {
			return port;
		}
		if (port->device_type == IO_SEGA_MULTI || port->device_type == IO_EA_MULTI_A) {
			for (int j = 0; j < 4; j++)
			{
				io_port *tap_port = port->device.multitap.ports + j;
				if (tap_port->device_type < IO_MOUSE && tap_port->device.pad.gamepad_num == gamepad_num) {
					return tap_port;
				}
			}
		}
	}
	return NULL;
}

static io_port *find_mouse(sega_io *io, uint8_t mouse_num)
{
	for (int i = 0; i < 3; i++)
	{
		io_port *port = io->ports + i;
		if (port->device_type == IO_MOUSE && port->device.mouse.mouse_num == mouse_num) {
			return port;
		}
		if (port->device_type == IO_SEGA_MULTI) {
			for (int j = 0; j < 4; j++)
			{
				io_port *tap_port = port->device.multitap.ports + j;
				if (tap_port->device_type == IO_MOUSE && tap_port->device.mouse.mouse_num == mouse_num) {
					return tap_port;
				}
			}
		}
	}
	return NULL;
}

static io_port *find_keyboard(sega_io *io)
{
	for (int i = 0; i < 3; i++)
	{
		io_port *port = io->ports + i;
		if (port->device_type == IO_SATURN_KEYBOARD || port->device_type == IO_XBAND_KEYBOARD) {
			return port;
		}
	}
	return NULL;
}

void io_port_gamepad_down(io_port *port, uint8_t button)
{
	gp_button_def *def = button_defs + button;
	port->input[def->states[0]] |= def->value;
	if (def->states[1] != GAMEPAD_NONE) {
		port->input[def->states[1]] |= def->value;
	}
}

void io_port_gamepad_up(io_port *port, uint8_t button)
{
	gp_button_def *def = button_defs + button;
	port->input[def->states[0]] &= ~def->value;
	if (def->states[1] != GAMEPAD_NONE) {
		port->input[def->states[1]] &= ~def->value;
	}
}

void io_gamepad_down(sega_io *io, uint8_t gamepad_num, uint8_t button)
{
	io_port *port = find_gamepad(io, gamepad_num);
	if (port) {
		io_port_gamepad_down(port, button);
	}
}

void io_gamepad_up(sega_io *io, uint8_t gamepad_num, uint8_t button)
{
	io_port *port = find_gamepad(io, gamepad_num);
	if (port) {
		io_port_gamepad_up(port, button);
	}
}

void io_mouse_down(sega_io *io, uint8_t mouse_num, uint8_t button)
{
	io_port *port = find_mouse(io, mouse_num);
	if (port) {
		port->input[0] |= button;
	}
}

void io_mouse_up(sega_io *io, uint8_t mouse_num, uint8_t button)
{
	io_port *port = find_mouse(io, mouse_num);
	if (port) {
		port->input[0] &= ~button;
	}
}

void io_mouse_motion_absolute(sega_io *io, uint8_t mouse_num, uint16_t x, uint16_t y)
{
	io_port *port = find_mouse(io, mouse_num);
	if (port) {
		port->device.mouse.cur_x = x;
		port->device.mouse.cur_y = y;
	}
}

void io_mouse_motion_relative(sega_io *io, uint8_t mouse_num, int32_t x, int32_t y)
{
	io_port *port = find_mouse(io, mouse_num);
	if (port) {
		port->device.mouse.cur_x += x;
		port->device.mouse.cur_y += y;
	}
}

void store_key_event(io_port *keyboard_port, uint16_t code)
{
	if (keyboard_port && keyboard_port->device.keyboard.write_pos != keyboard_port->device.keyboard.read_pos) {
		//there's room in the buffer, record this event
		keyboard_port->device.keyboard.events[keyboard_port->device.keyboard.write_pos] = code;
		if (keyboard_port->device.keyboard.read_pos == 0xFF) {
			//ring buffer was empty, update read_pos to indicate there is now data
			keyboard_port->device.keyboard.read_pos = keyboard_port->device.keyboard.write_pos;
		}
		keyboard_port->device.keyboard.write_pos = (keyboard_port->device.keyboard.write_pos + 1) & 7;
	}
}

void io_keyboard_down(sega_io *io, uint8_t scancode)
{
	store_key_event(find_keyboard(io), scancode);
}

void io_keyboard_up(sega_io *io, uint8_t scancode)
{
	store_key_event(find_keyboard(io), 0xF000 | scancode);
}

uint8_t io_has_keyboard(sega_io *io)
{
	return find_keyboard(io) != NULL;
}

static void set_serial_clock(io_port *port)
{
	switch(port->serial_ctrl >> 6)
	{
	case 0: port->serial_divider = 11186; break; //4800 bps
	case 1: port->serial_divider = 22372; break; //2400 bps
	case 2: port->serial_divider = 44744; break; //1200 bps
	case 3: port->serial_divider = 178976; break; //300 bps
	}
}

static char * sockfile_name;
//Beige connects the pads directly, there is no configuration to read
void io_set_gamepad(io_port *port, uint8_t device_type, uint8_t gamepad_num)
{
	port->device_type = device_type;
	port->device.pad.gamepad_num = gamepad_num;
	port->input[0] = port->input[1] = port->input[2] = 0;
	set_serial_clock(port);
}

#define TH 0x40
#define TR 0x20
#define TL 0x10
#define TH_TIMEOUT 56000
#define SLOW_RISE_DEVICE (30*7)
#define SLOW_RISE_INPUT (12*7)

static uint8_t get_output_value(io_port *port, uint32_t current_cycle, uint32_t slow_rise_delay)
{
	uint8_t output = (port->control | 0x80) & port->output;
	for (int i = 0; i < 8; i++)
	{
		if (!(port->control & 1 << i)) {
			if (port->slow_rise_start[i] != CYCLE_NEVER) {
				if (current_cycle - port->slow_rise_start[i] >= slow_rise_delay) {
					port->slow_rise_start[i] = CYCLE_NEVER;
					output |= 1 << i;
				}
			} else {
				output |= 1 << i;
			}
		}
	}
	return output;
}

void mouse_check_ready(io_port *port, uint32_t current_cycle)
{
	if (current_cycle >= port->device.mouse.ready_cycle) {
		port->device.mouse.tr_counter++;
		port->device.mouse.ready_cycle = CYCLE_NEVER;
		if (port->device.mouse.tr_counter == 3) {
			port->device.mouse.latched_x = port->device.mouse.cur_x;
			port->device.mouse.latched_y = port->device.mouse.cur_y;
			/* FIXME mouse mode owned by bindings now
			if (current_io->mouse_mode == MOUSE_ABSOLUTE) {
				//avoid overflow in absolute mode
				int deltax = port->device.mouse.latched_x - port->device.mouse.last_read_x;
				if (abs(deltax) > 255) {
					port->device.mouse.latched_x = port->device.mouse.last_read_x + (deltax > 0 ? 255 : -255);
				}
				int deltay = port->device.mouse.latched_y - port->device.mouse.last_read_y;
				if (abs(deltay) > 255) {
					port->device.mouse.latched_y = port->device.mouse.last_read_y + (deltay > 0 ? 255 : -255);
				}
			}*/
		}
	}
}

void multitap_check_ready(io_port *port, uint32_t current_cycle)
{
	if (current_cycle >= port->device.multitap.ready_cycle) {
		if (port->device.multitap.reset_state) {
			uint8_t output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
			if (output & TR) {
				port->input[0] |= TL;
				port->device.multitap.reset_state = 0;
			} else {
				port->input[0] &= TR;
			}
			port->device.multitap.ready_cycle = CYCLE_NEVER;
			return;
		}
		port->device.multitap.tr_counter++;
		port->device.multitap.ready_cycle = CYCLE_NEVER;
		switch (port->device.multitap.tr_counter)
		{
		case 1:
			for (int i = 0; i < 4; i++)
			{
				uint8_t id = io_data_read(port->device.multitap.ports + i, current_cycle);
				io_data_write(port->device.multitap.ports + i, 0, current_cycle);
				uint8_t value = io_data_read(port->device.multitap.ports + i, current_cycle);
				uint8_t pad_data = (id & 0x3F) | (value << 2 & 0xC0);
				id = (id & 0xA) | (id << 1 & 0xA);
				id |= (value & 0x5) | (value >> 1 & 0x5);
				id = (id & 0x9) | (id << 1 & 0x4) | (id >> 1 & 0x2);
				if (id == 0xD || id == 0xC) {
					port->device.multitap.data[i] = pad_data;
					io_data_write(port->device.multitap.ports + i, 0x40, current_cycle);
				} else if (id == 0x3) {
					//set TR to output for mouse
					io_control_write(port->device.multitap.ports + i, 0x60, current_cycle);
				}
				port->device.multitap.device_ids[i] = id;
			}
			port->input[0] = 0;
			break;
		case 2:
			for (int i = 0; i < 4; i++)
			{
				if (port->device.multitap.device_ids[i] == 0xC || port->device.multitap.device_ids[i] == 0xD) {
					io_data_write(port->device.multitap.ports + i, 0, current_cycle);
				} else if (port->device.multitap.device_ids[i] == 0x3) {
					//TODO: Fix delays so mouse has enough time to respond
					io_data_write(port->device.multitap.ports + i, 0x20, current_cycle);
				}
			}
			port->input[0] = 0x10;
			break;
		case 3:
			for (int i = 0; i < 4; i++)
			{
				if (port->device.multitap.device_ids[i] == 0xC || port->device.multitap.device_ids[i] == 0xD) {
					io_data_write(port->device.multitap.ports + i, 0x40, current_cycle);
					io_data_write(port->device.multitap.ports + i, 0, current_cycle);
					uint8_t value = io_data_read(port->device.multitap.ports + i, current_cycle);
					if (value & 0xF) {
						//3 button
						port->device.multitap.device_ids[i] = 0;
					} else {
						port->device.multitap.device_ids[i] = 1;
					}
				} else if (port->device.multitap.device_ids[i] == 0xC) {
					//TODO: Fix delays so mouse has enough time to respond
					io_data_write(port->device.multitap.ports + i, 0, current_cycle);
					port->device.multitap.device_ids[i] = 2;
				} else {
					port->device.multitap.device_ids[i] = 0xF;
				}
			}
			port->input[0] = port->device.multitap.device_ids[0];
			break;
		case 4:
			port->input[0] = 0x10 | port->device.multitap.device_ids[1];
			break;
		case 5:
			port->input[0] = port->device.multitap.device_ids[2];
			break;
		case 6:
			port->input[0] = 0x10 | port->device.multitap.device_ids[3];
			port->device.multitap.cur_port = 0;
			port->device.multitap.port_start = 7;
			break;
		default: {
			port->input[0] = (port->input[0] & ~TL) | ((~port->input[0]) & TL);
			uint8_t tr_diff = port->device.multitap.tr_counter - port->device.multitap.port_start;
			for (;;)
			{
				if (port->device.multitap.cur_port > 3) {
					return;
				}
				switch (port->device.multitap.device_ids[port->device.multitap.cur_port])
				{
				case 0:
					if (tr_diff) {
						port->input[0] = (port->input[0] & 0xF0) | (port->device.multitap.data[port->device.multitap.cur_port] >> 4);
						port->device.multitap.cur_port++;
						port->device.multitap.port_start = port->device.multitap.tr_counter + 1;
					} else {
						port->input[0] = (port->input[0] & 0xF0) | (port->device.multitap.data[port->device.multitap.cur_port] & 0xF);
					}
					return;
				case 1:
					if (tr_diff == 2) {
						uint8_t value = io_data_read(port->device.multitap.ports + port->device.multitap.cur_port, current_cycle);
						port->input[0] = (port->input[0] & 0xF0) | (value & 0xF);
						//finish 6-button cycle
						io_data_write(port->device.multitap.ports + port->device.multitap.cur_port, 0, current_cycle);
						port->device.multitap.cur_port++;
						port->device.multitap.port_start = port->device.multitap.tr_counter + 1;
					} else if (tr_diff) {
						io_data_write(port->device.multitap.ports + port->device.multitap.cur_port, 0x40, current_cycle);
						port->input[0] = (port->input[0] & 0xF0) | (port->device.multitap.data[port->device.multitap.cur_port] >> 4);
					} else {
						port->input[0] = (port->input[0] & 0xF0) | (port->device.multitap.data[port->device.multitap.cur_port] & 0xF);
					}
					return;
				case 2: {
					io_port *dst_port = port->device.multitap.ports + port->device.multitap.cur_port;
					uint8_t value = io_data_read(dst_port, current_cycle);
					io_data_write(dst_port, (~dst_port->output) & TR, current_cycle);
					if (tr_diff == 5) {
						port->device.multitap.cur_port++;
						port->device.multitap.port_start = port->device.multitap.tr_counter + 1;
					}
					return;
				}
				default:
					port->device.multitap.cur_port++;
					port->device.multitap.port_start = port->device.multitap.tr_counter;
				}
			}
		}
		}
	}
}

void io_adjust_cycles(io_port * port, uint32_t current_cycle, uint32_t deduction)
{
	/*uint8_t control = pad->control | 0x80;
	uint8_t th = control & pad->output;
	if (pad->input[GAMEPAD_TH0] || pad->input[GAMEPAD_TH1]) {
		printf("adjust_cycles | control: %X, TH: %X, GAMEPAD_TH0: %X, GAMEPAD_TH1: %X, TH Counter: %d, Timeout: %d, Cycle: %d\n", control, th, pad->input[GAMEPAD_TH0], pad->input[GAMEPAD_TH1], pad->th_counter,pad->timeout_cycle, current_cycle);
	}*/
	if (port->device_type == IO_GAMEPAD6)
	{
		if (current_cycle >= port->device.pad.timeout_cycle)
		{
			port->device.pad.th_counter = 0;
		} else {
			port->device.pad.timeout_cycle -= deduction;
		}
	} else if (port->device_type == IO_MOUSE) {
		mouse_check_ready(port, current_cycle);
		if (port->device.mouse.ready_cycle != CYCLE_NEVER) {
			port->device.mouse.ready_cycle -= deduction;
		}
	} else if (port->device_type == IO_SEGA_MULTI) {
		multitap_check_ready(port, current_cycle);
		if (port->device.multitap.ready_cycle != CYCLE_NEVER) {
			port->device.multitap.ready_cycle -= deduction;
		}
		for (int i = 0; i < 4; i++)
		{
			io_adjust_cycles(port->device.multitap.ports + i, current_cycle, deduction);
		}
	}
	for (int i = 0; i < 8; i++)
	{
		if (port->slow_rise_start[i] != CYCLE_NEVER) {
			if (port->slow_rise_start[i] >= deduction) {
				port->slow_rise_start[i] -= deduction;
			} else {
				port->slow_rise_start[i] = CYCLE_NEVER;
			}
		}
	}
	if (port->transmit_end >= deduction) {
		port->transmit_end -= deduction;
	} else {
		port->transmit_end = 0;
	}
	if (port->receive_end >= deduction) {
		port->receive_end -= deduction;
	} else {
		port->receive_end = 0;
	}
	if (port->last_poll_cycle >= deduction) {
		port->last_poll_cycle -= deduction;
	} else {
		port->last_poll_cycle = 0;
	}
}


const int mouse_delays[] = {112*7, 120*7, 96*7, 132*7, 104*7, 96*7, 112*7, 96*7};

enum {
	KB_SETUP,
	KB_READ,
	KB_WRITE
};

enum {
	SCTRL_BIT_TX_FULL = 1,
	SCTRL_BIT_RX_READY = 2,
	SCTRL_BIT_RX_ERROR = 4,
	SCTRL_BIT_RX_INTEN = 8,
	SCTRL_BIT_TX_ENABLE = 0x10,
	SCTRL_BIT_RX_ENABLE = 0x20
};

void io_run(io_port *port, uint32_t current_cycle)
{
	uint32_t new_serial_cycle = ((current_cycle - port->serial_cycle) / port->serial_divider) * port->serial_divider + port->serial_cycle;
	if (port->transmit_end && port->transmit_end <= new_serial_cycle) {
		port->transmit_end = 0;
		
		if (port->serial_ctrl & SCTRL_BIT_TX_ENABLE) {
			switch (port->device_type)
			{
			//TODO: think about how serial mode might interact with non-serial peripherals
			}
		}
	}
	if (!port->transmit_end && new_serial_cycle != port->serial_cycle && (port->serial_ctrl & SCTRL_BIT_TX_FULL)) {
		//there's a transmit byte pending and no byte is currently being sent
		port->serial_transmitting = port->serial_out;
		port->serial_ctrl &= ~SCTRL_BIT_TX_FULL;
		//1 start bit, 8 data bits and 1 stop bit
		port->transmit_end = new_serial_cycle + 10 * port->serial_divider;
	}
	port->serial_cycle = new_serial_cycle;
	if (port->serial_ctrl && SCTRL_BIT_RX_ENABLE) {
		if (port->receive_end && new_serial_cycle >= port->receive_end) {
			port->serial_in = port->serial_receiving;
			port->serial_ctrl |= SCTRL_BIT_RX_READY;
			port->receive_end = 0;
		}
		if (!port->receive_end) {
			switch(port->device_type)
			{
			//TODO: think about how serial mode might interact with non-serial peripherals
			}
		}
	}
}

void io_control_write(io_port *port, uint8_t value, uint32_t current_cycle)
{
	uint8_t changes = value ^ port->control;
	if (changes) {
		uint8_t old_output;
		if (port->device_type == IO_GAMEPAD6) {
			//slow IO rise could have caused a TH transition
			if (port->slow_rise_start[6] != CYCLE_NEVER && current_cycle - port->slow_rise_start[6] >= SLOW_RISE_DEVICE) {
				uint32_t rise_cycle = port->slow_rise_start[6] + SLOW_RISE_DEVICE;
				if (rise_cycle >= port->device.pad.timeout_cycle) {
					port->device.pad.th_counter = 0;
				}
				
				port->device.pad.th_counter++;
				port->device.pad.timeout_cycle = rise_cycle + TH_TIMEOUT;
			}
			old_output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
		}
		for (int i = 0; i < 8; i++)
		{
			if (!(value & 1 << i) && !(port->output & 1 << i)) {
				//port switched from output to input and the output value was 0
				//since there is a weak pull-up on input pins, this will lead
				//to a slow rise from 0 to 1 if the pin isn't being externally driven
				port->slow_rise_start[i] = current_cycle;
			} else {
				port->slow_rise_start[i] = CYCLE_NEVER;
			}
		}
		port->control = value;
		if (port->device_type == IO_GAMEPAD6) {
			uint8_t output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
			if (TH & (old_output ^ output)) {
				if (current_cycle >= port->device.pad.timeout_cycle) {
					port->device.pad.th_counter = 0;
				}
				if ((output & TH)) {
					port->device.pad.th_counter++;
				}
				port->device.pad.timeout_cycle = current_cycle + TH_TIMEOUT;
			}
		}
	}
}

void io_data_write(io_port * port, uint8_t value, uint32_t current_cycle)
{
	if (port->device_type == IO_GAMEPAD6) {
		//slow IO rise could have caused a TH transition
		if (port->slow_rise_start[6] != CYCLE_NEVER && current_cycle - port->slow_rise_start[6] >= SLOW_RISE_DEVICE) {
			uint32_t rise_cycle = port->slow_rise_start[6] + SLOW_RISE_DEVICE;
			if (rise_cycle >= port->device.pad.timeout_cycle) {
				port->device.pad.th_counter = 0;
			}
			
			port->device.pad.th_counter++;
			port->device.pad.timeout_cycle = rise_cycle + TH_TIMEOUT;
		}
	}
	uint8_t old_output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
	port->output = value;
	uint8_t output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
	switch (port->device_type)
	{
	case IO_GAMEPAD6:
		//check if TH has changed
		if ((old_output & TH) ^ (output & TH)) {
			if (current_cycle >= port->device.pad.timeout_cycle) {
				port->device.pad.th_counter = 0;
			}
			if ((output & TH)) {
				port->device.pad.th_counter++;
			}
			port->device.pad.timeout_cycle = current_cycle + TH_TIMEOUT;
		}
		break;
	case IO_MOUSE:
		mouse_check_ready(port, current_cycle);
		if (output & TH) {
			//request is over or mouse is being reset
			if (port->device.mouse.tr_counter) {
				//request is over
				port->device.mouse.last_read_x = port->device.mouse.latched_x;
				port->device.mouse.last_read_y = port->device.mouse.latched_y;
			}
			port->device.mouse.tr_counter = 0;
			port->device.mouse.ready_cycle = CYCLE_NEVER;
		} else {
			if ((output & TR) != (old_output & TR)) {
				int delay_index = port->device.mouse.tr_counter >= sizeof(mouse_delays)/sizeof(*mouse_delays) ? sizeof(mouse_delays)/sizeof(*mouse_delays)-1 : port->device.mouse.tr_counter;
				port->device.mouse.ready_cycle = current_cycle + mouse_delays[delay_index];
			}
		}
		break;
	case IO_SATURN_KEYBOARD:
		if (output & TH) {
			//request is over
			if (port->device.keyboard.tr_counter >= 10 && port->device.keyboard.read_pos != 0xFF) {
				//remove scan code from buffer
				port->device.keyboard.read_pos++;
				port->device.keyboard.read_pos &= 7;
				if (port->device.keyboard.read_pos == port->device.keyboard.write_pos) {
					port->device.keyboard.read_pos = 0xFF;
				}
			}
			port->device.keyboard.tr_counter = 0;
		} else {
			if ((output & TR) != (old_output & TR)) {
				port->device.keyboard.tr_counter++;
			}
		}
		break;
	case IO_XBAND_KEYBOARD:
		if (output & TH) {
			//request is over
			if (
				port->device.keyboard.mode == KB_READ && port->device.keyboard.tr_counter > 6
				&& (port->device.keyboard.tr_counter & 1)
			) {
				if (port->device.keyboard.events[port->device.keyboard.read_pos] & 0xFF00) {
					port->device.keyboard.events[port->device.keyboard.read_pos] &= 0xFF;
				} else {
					port->device.keyboard.read_pos++;
					port->device.keyboard.read_pos &= 7;
					if (port->device.keyboard.read_pos == port->device.keyboard.write_pos) {
						port->device.keyboard.read_pos = 0xFF;
					}
				}
			}
			port->device.keyboard.tr_counter = 0;
			port->device.keyboard.mode = KB_SETUP;
		} else {
			if ((output & TR) != (old_output & TR)) {
				port->device.keyboard.tr_counter++;
				if (port->device.keyboard.tr_counter == 2) {
					port->device.keyboard.mode = (output & 0xF) ? KB_READ : KB_WRITE;
				} else if (port->device.keyboard.mode == KB_WRITE) {
					switch (port->device.keyboard.tr_counter)
					{
					case 3:
						//host writes 0b0001
						break;
					case 4:
						//host writes 0b0000
						break;
					case 5:
						//host writes 0b0000
						break;
					case 6:
						port->device.keyboard.cmd = output << 4;
						break;
					case 7:
						port->device.keyboard.cmd |= output & 0xF;
						//TODO: actually do something with the command
						break;
					}
				} else if (
					port->device.keyboard.mode == KB_READ && port->device.keyboard.tr_counter > 7
					&& !(port->device.keyboard.tr_counter & 1)
				) {
					
					if (port->device.keyboard.events[port->device.keyboard.read_pos] & 0xFF00) {
						port->device.keyboard.events[port->device.keyboard.read_pos] &= 0xFF;
					} else {
						port->device.keyboard.read_pos++;
						port->device.keyboard.read_pos &= 7;
						if (port->device.keyboard.read_pos == port->device.keyboard.write_pos) {
							port->device.keyboard.read_pos = 0xFF;
						}
					}
				}
			}
		}
		break;
	case IO_SEGA_MULTI:
		multitap_check_ready(port, current_cycle);
		if (output & TH) {
			//request is over
			port->device.multitap.tr_counter = 0;
			if ((output & TR) != (old_output & TR)) {
				port->device.multitap.ready_cycle = current_cycle + 16 * 7;
				port->device.multitap.reset_state = 1;
			} else if (!port->device.multitap.reset_state) {
				port->device.multitap.ready_cycle = CYCLE_NEVER;
				port->input[0] = 0x13;
			}
			for (int i = 0; i < 4; i++)
			{
				io_control_write(port->device.multitap.ports + i, 0x40, current_cycle);
				io_data_write(port->device.multitap.ports + i, 0x40, current_cycle);
			}
		} else {
			if (old_output & TH) {
				port->input[0] = 0x1F;
			}
			if ((output & TR) != (old_output & TR)) {
				//TODO: measure actual delays
				port->device.multitap.ready_cycle = current_cycle + 16 * 7;
			}
		}
		break;
	case IO_EA_MULTI_A:
		if ((output & TH) != (old_output & TH)) {
			uint8_t port_num = port->device.multitap.cur_port == EA_PASSTHRU_MODE ? 1 : port->device.multitap.cur_port;
			if (port_num < 4) {
				io_data_write(port->device.multitap.ports + port_num, output & 0x40, current_cycle);
			}
		}
		break;
	case IO_EA_MULTI_B: {
		io_port *main_port = port->device.multitap.ports;
		io_port *passthru = main_port->device.multitap.ports + 1;
		if (main_port->device.multitap.cur_port == EA_PASSTHRU_MODE) {
			output &= port->control | 0x40;
			output |= io_data_read(passthru, current_cycle) & ~(port->control | 0x40);
		}
		uint8_t old_port = main_port->device.multitap.cur_port;
		if ((output & 0xF) == 0xC) {
			main_port->device.multitap.cur_port = output >> 4 & 7;
		} else {
			main_port->device.multitap.cur_port = EA_PASSTHRU_MODE;
		}
		if (old_port == EA_PASSTHRU_MODE && main_port->device.multitap.cur_port < 4) {
			//switched from passthru to multitap mode, set TH for selected controller to port A value
			output = get_output_value(main_port, current_cycle, SLOW_RISE_DEVICE);
			io_data_write(main_port->device.multitap.ports + main_port->device.multitap.cur_port, output & 0x40, current_cycle);
		} else if (main_port->device.multitap.cur_port == EA_PASSTHRU_MODE) {
			//in passhtru mode, set TH to controller 2 to port B value
			io_data_write(main_port->device.multitap.ports + 1, output & 0x40, current_cycle);
		}
		break;
	}
	}
	port->output = value;

}

void io_tx_write(io_port *port, uint8_t value, uint32_t current_cycle)
{
	io_run(port, current_cycle);
	port->serial_out = value;
	port->serial_ctrl |= SCTRL_BIT_TX_FULL;
}

void io_sctrl_write(io_port *port, uint8_t value, uint32_t current_cycle)
{
	io_run(port, current_cycle);
	port->serial_ctrl = (port->serial_ctrl & 0x7) | (value & 0xF8);
	set_serial_clock(port);
}

uint8_t get_scancode_bytes(io_port *port)
{
	if (port->device.keyboard.read_pos == 0xFF) {
		return 0;
	}
	uint8_t bytes = 0, read_pos = port->device.keyboard.read_pos;
	do {
		bytes += port->device.keyboard.events[read_pos] & 0xFF00 ? 2 : 1;
		read_pos++;
		read_pos &= 7;
	} while (read_pos != port->device.keyboard.write_pos);
	
	return bytes;
}

uint8_t io_data_read(io_port * port, uint32_t current_cycle)
{
	uint8_t output = get_output_value(port, current_cycle, SLOW_RISE_DEVICE);
	uint8_t control = port->control | 0x80;
	uint8_t th = output & 0x40;
	uint8_t input;
	uint8_t device_driven;
	if (current_cycle - port->last_poll_cycle > MIN_POLL_INTERVAL) {
		port->last_poll_cycle = current_cycle;
	}
	switch (port->device_type)
	{
	case IO_GAMEPAD2:
		input = ~port->input[GAMEPAD_TH1];
		device_driven = 0x3F;
		break;
	case IO_GAMEPAD3:
	{
		input = port->input[th ? GAMEPAD_TH1 : GAMEPAD_TH0];
		if (!th) {
			input |= 0xC;
		}
		//controller output is logically inverted
		input = ~input;
		device_driven = 0x3F;
		break;
	}
	case IO_GAMEPAD6:
	{
		if (current_cycle >= port->device.pad.timeout_cycle) {
			port->device.pad.th_counter = 0;
		}
		/*if (port->input[GAMEPAD_TH0] || port->input[GAMEPAD_TH1]) {
			printf("io_data_read | control: %X, TH: %X, GAMEPAD_TH0: %X, GAMEPAD_TH1: %X, TH Counter: %d, Timeout: %d, Cycle: %d\n", control, th, port->input[GAMEPAD_TH0], port->input[GAMEPAD_TH1], port->th_counter,port->timeout_cycle, context->current_cycle);
		}*/
		if (th) {
			if (port->device.pad.th_counter == 3) {
				//B and C are still there
				input = port->input[GAMEPAD_EXTRA] | (port->input[GAMEPAD_TH1] & 0x30);
			} else {
				input = port->input[GAMEPAD_TH1];
			}
		} else {
			if (port->device.pad.th_counter == 2) {
				input = port->input[GAMEPAD_TH0] | 0xF;
			} else if(port->device.pad.th_counter == 3) {
				input = port->input[GAMEPAD_TH0]  & 0x30;
			} else {
				input = port->input[GAMEPAD_TH0] | 0xC;
			}
		}
		//controller output is logically inverted
		input = ~input;
		device_driven = 0x3F;
		break;
	}
	case IO_MOUSE:
	{
		mouse_check_ready(port, current_cycle);
		uint8_t tr = output & TR;
		if (th) {
			if (tr) {
				input = 0x10;
			} else {
				input = 0;
			}
		} else {

			int16_t delta_x = port->device.mouse.latched_x - port->device.mouse.last_read_x;
			int16_t delta_y = port->device.mouse.last_read_y - port->device.mouse.latched_y;
			switch (port->device.mouse.tr_counter)
			{
			case 0:
				input = 0xB;
				break;
			case 1:
			case 2:
				input = 0xF;
				break;
			case 3:
				input = 0;
				if (delta_y > 255 || delta_y < -255) {
					input |= 8;
				}
				if (delta_x > 255 || delta_x < -255) {
					input |= 4;
				}
				if (delta_y < 0) {
					input |= 2;
				}
				if (delta_x < 0) {
					input |= 1;
				}
				break;
			case 4:
				input = port->input[0];
				break;
			case 5:
				input = delta_x >> 4 & 0xF;
				break;
			case 6:
				input = delta_x & 0xF;
				break;
			case 7:
				input = delta_y >> 4 & 0xF;
				break;
			case 8:
			default:
				input = delta_y & 0xF;
				break;
			}
			input |= ((port->device.mouse.tr_counter & 1) == 0) << 4;
		}
		device_driven = 0x1F;
		break;
	}
	case IO_SATURN_KEYBOARD:
	{
		if (th) {
			input = 0x11;
		} else {
			uint8_t tr = output & TR;
			uint16_t code = port->device.keyboard.read_pos == 0xFF ? 0 
				: port->device.keyboard.events[port->device.keyboard.read_pos];
			switch (port->device.keyboard.tr_counter)
			{
			case 0:
				input = 1;
				break;
			case 1:
				//Saturn peripheral ID
				input = 3;
				break;
			case 2:
				//data size
				input = 4;
				break;
			case 3:
				//d-pad
				//TODO: set these based on keyboard state
				input = 0xF;
				break;
			case 4:
				//Start ABC
				//TODO: set these based on keyboard state
				input = 0xF;
				break;
			case 5:
				//R XYZ
				//TODO: set these based on keyboard state
				input = 0xF;
				break;
			case 6:
				//L and KBID
				//TODO: set L based on keyboard state
				input = 0x8;
				break;
			case 7:
				//Capslock, Numlock, Scrolllock
				//TODO: set these based on keyboard state
				input = 0;
				break;
			case 8:
				input = 6;
				if (code & 0xFF00) {
					//break
					input |= 1;
				} else if (code) {
					input |= 8;
				}
				break;
			case 9:
				input = code >> 4 & 0xF;
				break;
			case 10:
				input = code & 0xF;
				break;
			case 11:
				input = 0;
				break;
			default:
				input = 1;
				break;
			}
			input |= ((port->device.keyboard.tr_counter & 1) == 0) << 4;
		}
		device_driven = 0x1F;
		break;
	}
	case IO_XBAND_KEYBOARD:
	{
		if (th) {
			input = 0x1C;
		} else {
			uint8_t size;
			if (port->device.keyboard.mode == KB_SETUP || port->device.keyboard.mode == KB_READ) {
				switch (port->device.keyboard.tr_counter)
				{
				case 0:
					input = 0x3;
					break;
				case 1:
					input = 0x6;
					break;
				case 2:
					//This is where thoe host indicates a read or write
					//presumably, the keyboard only outputs this if the host
					//is not already driving the data bus low
					input = 0x9;
					break;
				case 3:
					size = get_scancode_bytes(port);
					if (size) {
						++size;
					}
					if (size > 15) {
						size = 15;
					}
					input = size;
					break;
				case 4:
				case 5:
					//always send packet type 0 for now
					input = 0;
					break;
				default:
					if (port->device.keyboard.read_pos == 0xFF) {
						//we've run out of bytes
						input = 0;
					} else if (port->device.keyboard.events[port->device.keyboard.read_pos] & 0xFF00) {
						if (port->device.keyboard.tr_counter & 1) {
							input = port->device.keyboard.events[port->device.keyboard.read_pos] >> 8 & 0xF;
						} else {
							input = port->device.keyboard.events[port->device.keyboard.read_pos] >> 12;
						}
					} else {
						if (port->device.keyboard.tr_counter & 1) {
							input = port->device.keyboard.events[port->device.keyboard.read_pos] & 0xF;
						} else {
							input = port->device.keyboard.events[port->device.keyboard.read_pos] >> 4;
						}
					}
					break;
				}
			} else {
				input = 0xF;
			}
			input |= ((port->device.keyboard.tr_counter & 1) == 0) << 4;
		}
		//this is not strictly correct at all times, but good enough for now
		device_driven = 0x1F;
		break;
	}
	case IO_SEGA_MULTI:
		multitap_check_ready(port, current_cycle);
		device_driven = 0x1F;
		input = port->input[0];
		break;
	case IO_EA_MULTI_A:
		device_driven = 0x3F;
		if (port->device.multitap.cur_port == EA_PASSTHRU_MODE) {
			input = io_data_read(port->device.multitap.ports, current_cycle);
		} else if (port->device.multitap.cur_port < 4) {
			input = io_data_read(port->device.multitap.ports + port->device.multitap.cur_port, current_cycle);
		} else {
			input = 0x3C;
		}
		break;
	case IO_EA_MULTI_B: {
		io_port *main_port = port->device.multitap.ports;
		if (main_port->device.multitap.cur_port == EA_PASSTHRU_MODE) {
			input = io_data_read(main_port->device.multitap.ports + 1, current_cycle);
			device_driven = 0x3F;
		} else {
			input = 0;
			device_driven = 0;
		}
		break;
	}
	default:
		input = 0;
		device_driven = 0;
		break;
	}
	uint8_t value = (input & (~control) & device_driven) | (port->output & control);
	//deal with pins that are configured as inputs, but not being actively driven by the device
	uint8_t floating = (~device_driven) & (~control);
	if (floating) {
		value |= get_output_value(port, current_cycle, SLOW_RISE_INPUT) & floating;
	}
	/*if (port->input[GAMEPAD_TH0] || port->input[GAMEPAD_TH1]) {
		printf ("value: %X\n", value);
	}*/
	return value;
}

uint8_t io_rx_read(io_port * port, uint32_t current_cycle)
{
	io_run(port, current_cycle);
	port->serial_ctrl &= ~SCTRL_BIT_RX_READY;
	return port->serial_in;
}

uint8_t io_sctrl_read(io_port *port, uint32_t current_cycle)
{
	io_run(port, current_cycle);
	return port->serial_ctrl;
}

uint32_t io_next_interrupt(io_port *port, uint32_t current_cycle)
{
	
	if (port->serial_ctrl & SCTRL_BIT_RX_INTEN) {
		if (port->serial_ctrl & SCTRL_BIT_RX_READY) {
			return current_cycle;
		}
		if ((port->serial_ctrl & SCTRL_BIT_RX_ENABLE) && port->receive_end) {
			return port->receive_end;
		}
	}
	/*if (port->control & 0x80) {
		//TODO: handle external interrupts from TH transitions
	}*/
	return CYCLE_NEVER;
}
