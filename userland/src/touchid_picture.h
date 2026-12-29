/*
 * touchid_picture.h: the picture of the "Fingerprints" page's setup (touchid_picture.m): the phone's back, a finger touching the reader,
 * then the ridges that fill as the finger is saved.
 */
#ifndef _TOUCHID_PICTURE_H_
#define _TOUCHID_PICTURE_H_

#import <UIKit/UIKit.h>
#include <stdint.h>

#define INTRO     5.1           /* seconds, as the film has it */

UIColor *tid_two(uint32_t light, uint32_t dark);        /* a colour for the light appearance and one for the dark */
#define GROUND  tid_two(0xffffff, 0x000000)

@interface TIDPicture : UIView
@property (nonatomic) double time;              /* of the film: 0 the phone's back .. INTRO only the print */
@property (nonatomic) double progress;          /* 0 .. 1, how much of the print is red */
@property (nonatomic) BOOL held;                /* a finger is on the reader now: the print gives a little */
- (void)show;
- (void)cheer;                                  /* the finger is saved: one beat */
@end

#endif
