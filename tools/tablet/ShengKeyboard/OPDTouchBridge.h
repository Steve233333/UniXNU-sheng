// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compatibility facade for the OPPO keyboard core.  The keyboard Swift sources
// were written against this Objective-C bridge; on Sheng it talks only to the
// TCC-free 0x2717:0x6f02 Feature Report 7 control surface.

#import <AppKit/AppKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^OPDTouchEdgeHandler)(BOOL isDown, double normX, double normY);

@interface OPDTouchBridge : NSObject

@property(nonatomic, readonly) uint32_t mode;
@property(nonatomic, readonly) BOOL hasExternalHardwareKeyboard;
@property(nonatomic, copy, nullable) OPDTouchEdgeHandler onTouchScreenEdge;

- (void)start;
- (void)stop;

- (BOOL)sendKeyStateMods:(uint8_t)mods
                    keys:(nullable const uint8_t *)keys
                   count:(uint32_t)count;
- (BOOL)sendConsumerTap:(uint16_t)usage;
- (BOOL)clearAllKeys;

- (BOOL)syncLogicalPanelFrame:(NSRect)panelFrame
                inScreenFrame:(NSRect)screenFrame
                  rotationDeg:(int32_t)rotationDeg;
- (BOOL)syncSecondaryLogicalPanelFrame:(NSRect)panelFrame
                         inScreenFrame:(NSRect)screenFrame
                           rotationDeg:(int32_t)rotationDeg;
- (BOOL)clearDirectTouchRect;
- (void)setTouchMode:(uint32_t)newMode;
- (NSString *)diagnosticSummary;

@end

NS_ASSUME_NONNULL_END
